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
/* File: Main source                                            */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include <fcntl.h>
#include <limits.h> /* INT_MAX, capping the backing table's size */
#include <stdint.h> /* uint64_t for the pause mixer (already a hard dep via md5.h) */

/* File defs */
#include "htscore.h"
#include "htssandbox.h"
#include "htsbundle.h"

#include "htssitemap.h"
#include "htswarc.h"
#include "htschanges.h"
#include "htsmanifest.h"
#include "htscontrol.h"
#include "htsevents.h"
#include "htspatterns.h"
#include "htsengine.h"
#include "htsrun.h"
#include "htssinglefile.h"

/* specific definitions */
#include "htsbase.h"
#include "htsio.h"
#include "htsnet.h"
#include "htsshared.h"
#include "htsbauth.h"
#include "htsmd5.h"
#include "htsindex.h"

/* external modules */
#include "htsmodules.h"

// htswrap_add
#include "htswrap.h"

// parser
#include "htsparse.h"
#include "htsmirror.h"

/* Cache */
#include "htszlib.h"

/* Charset handling */
#include "htscharset.h"

/* Dynamic typed arrays */
#include "htsarrays.h"
#include "htsarena.h"
#include "htscmdline.h"
#include "htslines.h"

/* Schedule more links from the heap into free slots. */
static void back_fill(struct_back *sback, httrackp *opt, cache_back *cache,
                      int ptr, int numero_passe);

/* END specific definitions */

/* Close the ZIP cache, logging a failed final write such as a full disk.
   Returns HTS_FALSE only when that write failed. */
static hts_boolean cache_zip_close(httrackp *opt, cache_back *cache,
                                   const char *comment) {
  hts_boolean ok = HTS_TRUE;

  if (cache->zipOutput != NULL) {
    if (zipClose(cache->zipOutput, comment) != ZIP_OK) {
      ok = HTS_FALSE;
      hts_log_print(opt, LOG_ERROR | LOG_ERRNO,
                    "cache: could not write hts-cache/new.zip");
    }
    cache->zipOutput = NULL;
  }
  return ok;
}

/* Close *fp, if open. Did every write to it reach the file? */
static hts_boolean cache_file_close(httrackp *opt, FILE **fp,
                                    const char *name) {
  hts_boolean ok;

  if (*fp == NULL)
    return HTS_TRUE;
  ok = !ferror(*fp);
  if (fclose(*fp) != 0)
    ok = HTS_FALSE;
  *fp = NULL;
  if (!ok)
    hts_log_print(opt, LOG_ERROR, "cache: could not write %s", name);
  return ok;
}

/* Close hts-cache/new.lst and new.txt, noting a failed write in cache. */
static void cache_lists_close(httrackp *opt, cache_back *cache) {
  if (!cache_file_close(opt, &cache->txt, "hts-cache/new.txt"))
    cache->cacheLost = HTS_TRUE;
  opt->state.strc.lst = NULL;
  if (!cache_file_close(opt, &cache->lst, "hts-cache/new.lst"))
    cache->indexLost = HTS_TRUE;
}

/* external modules */
extern int hts_parse_externals(htsmoduleStruct * str);
extern void htspe_init(void);

// Début de httpmirror, routines annexes

// au cas où nous devons quitter rapidement xhttpmirror (plus de mémoire, etc)
// note: partir de liens_max.. vers 0.. sinon erreur de violation de mémoire: les liens suivants
// ne sont plus à nous.. agh! [dur celui-là]
#define HTMLCHECK_UNINIT { \
hts_log_print(opt, LOG_INFO, "engine: end"); \
RUN_CALLBACK0(opt, end); \
}

#define XH_extuninit                                                           \
  do {                                                                         \
    HTMLCHECK_UNINIT                                                           \
    hts_record_free(opt);                                                      \
    if (filters && filters[0]) {                                               \
      freet(filters[0]);                                                       \
      filters[0] = NULL;                                                       \
    }                                                                          \
    if (filters) {                                                             \
      freet(filters);                                                          \
      filters = NULL;                                                          \
    }                                                                          \
    back_delete_all(opt, &cache, sback);                                       \
    back_transfers_publish(opt, NULL, -1);                                     \
    back_free(&sback);                                                         \
    checkrobots_free(&robots);                                                 \
    /* after hts-run.json, so a failed close can only be logged */             \
    (void) !cache_zip_close(                                                   \
        opt, &cache, "Created by HTTrack Website Copier/" HTTRACK_VERSION);    \
    if (cache.zipInput) {                                                      \
      unzClose(cache.zipInput);                                                \
      cache.zipInput = NULL;                                                   \
    }                                                                          \
    if (cache.prev_saves) {                                                    \
      coucal_delete(&cache.prev_saves);                                        \
    }                                                                          \
    if (cache.prev_refs) {                                                     \
      coucal_delete(&cache.prev_refs);                                         \
    }                                                                          \
    (void) !cache_file_close(opt, &cache.txt, "hts-cache/new.txt");            \
    opt->state.strc.lst = NULL;                                                \
    (void) !cache_file_close(opt, &cache.lst, "hts-cache/new.lst");            \
    if (opt->log != NULL)                                                      \
      fflush(opt->log);                                                        \
    if (makestat_fp) {                                                         \
      fclose(makestat_fp);                                                     \
      makestat_fp = NULL;                                                      \
    }                                                                          \
    if (maketrack_fp) {                                                        \
      fclose(maketrack_fp);                                                    \
      maketrack_fp = NULL;                                                     \
    }                                                                          \
    if (opt->accept_cookie && strnotempty(StringBuff(opt->cookies_file))) {    \
      if (cookies_file_refused > 0)                                            \
        hts_log_print(opt, LOG_WARNING,                                        \
                      "Cookies: %s is left unchanged, because %d of its "      \
                      "lines would be lost",                                   \
                      StringBuff(opt->cookies_file), cookies_file_refused);    \
      else if (cookies_file_refused != COOKIE_LOAD_KEEP) /* it said why */     \
        cookie_save_replacing(opt, opt->cookie,                                \
                              StringBuff(opt->cookies_file));                  \
    } else if (opt->accept_cookie && cookies_file_refused != COOKIE_LOAD_KEEP) \
      cookie_save(opt, opt->cookie, hts_logpath(opt, "cookies.txt"));          \
    bauth_free(&cookie);                                                       \
    if (makeindex_fp) {                                                        \
      fclose(makeindex_fp);                                                    \
      makeindex_fp = NULL;                                                     \
    }                                                                          \
    if (cache_hashtable) {                                                     \
      coucal_delete(&cache_hashtable);                                         \
    }                                                                          \
    if (cache_tests) {                                                         \
      coucal_delete(&cache_tests);                                             \
    }                                                                          \
    if (cache_kept) {                                                          \
      coucal_delete(&cache_kept);                                              \
    }                                                                          \
    if (template_header) {                                                     \
      freet(template_header);                                                  \
      template_header = NULL;                                                  \
    }                                                                          \
    if (template_body) {                                                       \
      freet(template_body);                                                    \
      template_body = NULL;                                                    \
    }                                                                          \
    if (template_footer) {                                                     \
      freet(template_footer);                                                  \
      template_footer = NULL;                                                  \
    }                                                                          \
    hash_free(&hash);                                                          \
    opt->hash = NULL;                                                          \
  } while (0)
#define XH_uninit do { XH_extuninit; if (r.adr) { freet(r.adr); r.adr=NULL; } } while(0)

static void owned_begin(httrackp *opt);

struct lien_buffers {
  /* Main array of pointers. 
     This is the real "lien_url **liens" pointer base. */
  TypedArray(lien_url*) ptr;
  /* Strings and structures both live where their addresses cannot move: the
     entries below point into them. */
  hts_arena strings;
  hts_arena liens;
};

// duplicate a string, or return NULL upon error (out-of-memory)
static char *hts_record_link_strdup_(httrackp *opt, const char *s) {
  lien_buffers *const liensbuf = opt->liensbuf;
  char *s_dup;

  assertf(liensbuf != NULL);
  s_dup = hts_arena_strdup(&liensbuf->strings, s);
  return s_dup;
}

static char* hts_record_link_strdup(httrackp *opt, const char *s) {
  assertf(opt != NULL);
  assertf(s != NULL);
  return hts_record_link_strdup_(opt, s);
}

/* Index of the most recently recorded link. */
static size_t hts_record_link_latest(httrackp *opt) {
  lien_buffers *const liensbuf = opt->liensbuf;

  assertf(TypedArraySize(liensbuf->ptr) != 0);
  return TypedArraySize(liensbuf->ptr) - 1;
}

// returns a new zeroed lien_url entry, 
// or (size_t) -1 upon error (out-of-memory)
// the returned index is the osset within opt->liens[]
static size_t hts_record_link_alloc(httrackp *opt) {
  lien_buffers *const liensbuf = opt->liensbuf;
  lien_url *link;

  assertf(opt != NULL);
  assertf(liensbuf != NULL);

  // Limit the number of links
  if (opt->maxlink > 0 &&
      TypedArraySize(liensbuf->ptr) >= (size_t) opt->maxlink) {
    return (size_t) -1;
  }

  // The entries are pointed at from elsewhere, so they must keep their address
  link = (lien_url *) hts_arena_alloc(&liensbuf->liens, sizeof(*link));
  if (link == NULL) {
    return (size_t) -1;
  }
  memset(link, 0, sizeof(*link));

  // Add new lien_url pointer to the array of links, plus the guard NULL
  if (!TypedArrayReserve(liensbuf->ptr, 2)) {
    return (size_t) -1;
  }
  TypedArrayAdd(liensbuf->ptr, link);
  TypedArrayTail(liensbuf->ptr) = NULL;

  // Update pointer as it may have changed,
  // and update heap top index
  opt->liens = TypedArrayElts(liensbuf->ptr);
  assertf(TypedArraySize(liensbuf->ptr) != 0);
  assertf(TypedArraySize(liensbuf->ptr) < ( (unsigned int) -1 ) / 2);
  opt->lien_tot = (int) TypedArraySize(liensbuf->ptr);

  // return tail
  return hts_record_link_latest(opt);
}

/* Undo hts_record_link_alloc(), so no half-built entry stays in the table. */
static void hts_record_link_drop_latest(httrackp *opt) {
  lien_buffers *const liensbuf = opt->liensbuf;

  assertf(TypedArraySize(liensbuf->ptr) != 0);
  TypedArraySize(liensbuf->ptr)--;
  TypedArrayElts(liensbuf->ptr)[TypedArraySize(liensbuf->ptr)] = NULL;
  opt->lien_tot = (int) TypedArraySize(liensbuf->ptr);
}

hts_boolean hts_record_init(httrackp *opt) {
  if (opt->liensbuf == NULL) {
    opt->liensbuf = calloct(sizeof(*opt->liensbuf), 1);
  }
  return opt->liensbuf != NULL;
}

// wipe records
void hts_record_free(httrackp *opt) {
  lien_buffers *const liensbuf = opt->liensbuf;

  if (liensbuf != NULL) {
    TypedArrayFree(liensbuf->ptr);

    hts_arena_free(&liensbuf->strings);
    hts_arena_free(&liensbuf->liens);

    freet(opt->liensbuf);
    opt->liensbuf = NULL;
  }

  opt->liens = NULL;  // no longer defined
}

static hts_boolean hts_record_link_(httrackp *opt, const char *address,
                                    const char *file, const char *save,
                                    const char *ref_address,
                                    const char *ref_file, const char *codebase,
                                    hts_boolean probe) {
  // create a new entry
  const size_t lien_tot = hts_record_link_alloc(opt);
  lien_url*const link = lien_tot != (size_t) -1 ? opt->liens[lien_tot] : NULL;
  if (link == NULL) {
    return HTS_FALSE;
  }
  // record string fields
  if ( (link->adr = hts_record_link_strdup(opt, address)) == NULL
    || (link->fil = hts_record_link_strdup(opt, file)) == NULL
    || (link->sav = hts_record_link_strdup(opt, save)) == NULL
    || (link->former_adr = hts_record_link_strdup(opt, ref_address)) == NULL
    || (link->former_fil = hts_record_link_strdup(opt, ref_file)) == NULL
    ) {
    hts_record_link_drop_latest(opt);
    return HTS_FALSE;
  }

  // record codebase for java classes
  if (codebase != NULL) {
    const size_t len = strlen(file);
    if (len > 6 && strncmp(&file[len - 6], ".class", 6) == 0) {
      if ((link->cod = hts_record_link_strdup(opt, codebase)) == NULL) {
        hts_record_link_drop_latest(opt);
        return HTS_FALSE;
      }
    }
  }

  // add entry in the hashtables
  if (probe)
    hash_write_probe(opt->hash, lien_tot);
  else
    hash_write(opt->hash, lien_tot);

  return HTS_TRUE;
}

/* See htscore.h. */
hts_boolean hts_maxlinks_no_room(const httrackp *opt) {
  return opt->maxlink > 0 && opt->lien_tot + 2 > opt->maxlink;
}

/* hts_record_link(), or hts_record_probe() when probe is set. */
static hts_boolean record_link(httrackp *opt, const char *address,
                               const char *file, const char *save,
                               const char *ref_address, const char *ref_file,
                               const char *codebase, hts_boolean probe) {
  hts_boolean success;

  hts_secret_add_login(opt, address);
  success = hts_record_link_(opt, address, file, save, ref_address, ref_file,
                             codebase, probe);
  if (success && !probe)
    hts_control_queued(opt, address, file);
  if (!success && opt->maxlink > 0 && opt->lien_tot >= opt->maxlink) {
    hts_log_print(opt, LOG_PANIC, "Too many links (links=%ld, limit=%ld)",
                  (long int) heap_top_index(opt), (long int) opt->maxlink);
    hts_log_print(opt, LOG_INFO,
      "To avoid that: use #L option for more links (example: -#L1000000, or -#L0 to disable)");
  } else if (!success) {
    hts_log_print(opt, LOG_PANIC, "Not enough memory to record a link");
  }
  return success;
}

hts_boolean hts_record_link(httrackp *opt, const char *address,
                            const char *file, const char *save,
                            const char *ref_address, const char *ref_file,
                            const char *codebase) {
  return record_link(opt, address, file, save, ref_address, ref_file, codebase,
                     HTS_FALSE);
}

hts_boolean hts_record_probe(httrackp *opt, const char *address,
                             const char *file) {
  if (!record_link(opt, address, file, "", "", "", NULL, HTS_TRUE))
    return HTS_FALSE;
  heap_top(opt)->testmode = 1;
  return HTS_TRUE;
}

hts_boolean hts_record_robots_txt(httrackp *opt, const char *adr,
                                  const char *fil, int ptr, int numero_passe,
                                  const char *typed_adr,
                                  const char *typed_fil) {
  robots_wizard *const robots = (robots_wizard *) opt->robotsptr;
  char BIGSTK probe[HTS_URLMAXSIZE * 2];
  char BIGSTK typed_host[HTS_URLMAXSIZE * 2];
  hts_boolean typed, upgraded = HTS_FALSE;

  if (!adr_drop_login(HTS_BUF(probe), adr))
    return HTS_FALSE;
  /* a start URL that moved to another host typed no login for it */
  typed = typed_adr != NULL && adr_drop_login(HTS_BUF(typed_host), typed_adr) &&
          hts_streq_ci(typed_host, probe);
  if (typed &&
      !adr_login_for_path(HTS_BUF(probe), typed_adr, typed_fil, "/robots.txt"))
    return HTS_FALSE;
  if (checkrobots(robots, adr, "") == -1) {
    if (!typed || !robots_upgrade_probe(robots, probe))
      return HTS_TRUE;
    upgraded = HTS_TRUE;
  } else {
    robots_claim(opt, robots, probe);
    if (checkrobots(robots, adr, "") != -1) {
      hts_log_print(opt, LOG_ERROR, "Unexpected robots.txt error at %d",
                    __LINE__);
      return HTS_TRUE;
    }
  }
  if (!hts_record_link(opt, probe, "/robots.txt", "", "", "", NULL))
    return HTS_FALSE;
  /* Like the sitemap seed's probe, so a failed answer still reaches
     hts_sitemap_robots() and its /sitemap.xml fallback. */
  if (upgraded) {
    hts_link_set_self_parented(opt, 0, hts_max_int(0, numero_passe));
    heap_top(opt)->retry = 0; /* as the first probe: one try */
    hts_log_print(opt, LOG_DEBUG, "robots.txt added again at %s",
                  adr_nologin(opt, adr));
    return HTS_TRUE;
  }
  heap_top(opt)->testmode = 0;
  heap_top(opt)->premier = heap_top_index(opt);
  heap_top(opt)->precedent = ptr;
  heap_top(opt)->depth = 0;
  heap_top(opt)->pass2 = hts_max_int(0, numero_passe);
  heap_top(opt)->retry = 0;
  hts_log_print(opt, LOG_DEBUG, "robots.txt added at %s",
                adr_nologin(opt, adr));
  return HTS_TRUE;
}

void hts_link_set_self_parented(httrackp *opt, int depth, int pass2) {
  lien_url *const link = heap_top(opt);

  link->testmode = 0;
  link->link_import = 0;
  link->depth = depth;
  link->pass2 = pass2;
  link->retry = opt->retry;
  link->premier = heap_top_index(opt);
  link->precedent = heap_top_index(opt);
}

void hts_invalidate_link(httrackp * opt, int lpos) {
  /* devalidate entry  */
  opt->liens[lpos]->pass2 = -1;
}

// Write the makeindex footer (refresh meta when makeindex_links==1), close
// the file, then run usercommand.
void hts_finish_makeindex(httrackp *opt, int *makeindex_done,
                          FILE **makeindex_fp, int makeindex_links,
                          const char *makeindex_firstlink,
                          const char *template_footer, const char *adr,
                          const char *fil) {
  if (!*makeindex_done) {
    if (*makeindex_fp) {
      /* sized off link_escaped below, so a long first link is not clipped */
      char BIGSTK tempo[HTS_URLMAXSIZE * 2 + 64];
      if (makeindex_links == 1) {
        char BIGSTK link_escaped[HTS_URLMAXSIZE * 2];
        escape_uri_utf(makeindex_firstlink, HTS_SIZED(link_escaped));
        /* no redirect beats one pointing at a clipped URL */
        if (!sprintfbuff(
                tempo,
                "<meta HTTP-EQUIV=\"Refresh\" CONTENT=\"0; URL=%s\">" CRLF,
                link_escaped)) {
          hts_log_print(opt, LOG_WARNING,
                        "index redirect omitted: first link too long (%s)",
                        makeindex_firstlink);
          tempo[0] = '\0';
        }
      } else
        tempo[0] = '\0';
      hts_template_format(*makeindex_fp, template_footer,
                          "<!-- Mirror and index made by HTTrack Website "
                          "Copier/" HTTRACK_VERSION " " HTTRACK_AFF_AUTHORS
                          " -->",
                          tempo, /* EOF */ NULL);
      fflush(*makeindex_fp);
      fclose(*makeindex_fp);
      *makeindex_fp = NULL;
      hts_owned_note(
          opt, hts_optpath(opt, StringBuff(opt->path_html_utf8), "index.html"),
          HTS_OWNED_THIS_RUN);
      usercommand(
          opt, 0, NULL,
          hts_optpath(opt, StringBuff(opt->path_html_utf8), "index.html"), adr,
          fil);
    }
  }
  *makeindex_done = 1;
}

/* Write body to fp with mark inserted at byte offset at, then close it. On
   failure errno says why. */
static hts_boolean hts_write_marked_and_close(FILE *fp, hts_span body,
                                              size_t at, hts_span mark) {
  hts_boolean written = hts_fwrite_span(hts_span_at(body.p, at), fp) &&
                        hts_fwrite_span(mark, fp) &&
                        hts_fwrite_span(hts_span_skip(body, at), fp);
  int last_errno = written ? 0 : errno;

  /* a body small enough to sit in stdio's buffer only fails at fclose */
  if (fclose(fp) != 0) {
    written = HTS_FALSE;
    last_errno = errno;
  }
  if (!written)
    errno = last_errno;
  return written;
}

/* Write body to fp, then close it. On failure errno says why. */
static hts_boolean hts_write_and_close(FILE *fp, hts_span body) {
  return hts_write_marked_and_close(fp, body, 0, hts_span_of(""));
}

/* Write body, r's reply, to fp, then close it. A copy that its HTTP charset
   would no longer reach gets the mark that says it, unless the parser wrote
   one. A script not in UTF-8 is converted to it. save is the file's name. */
static hts_boolean hts_write_reply_and_close(httrackp *opt, const htsblk *r,
                                             FILE *fp, hts_span body,
                                             const char *save,
                                             hts_boolean parsed) {
  char mark[sizeof(HTS_CHARSET_META_OPEN) + sizeof(r->charset) +
            sizeof(HTS_CHARSET_META_CLOSE)];
  hts_mark_kind kind;
  size_t at;

  /* the parser's own rule for its charset meta */
  if (!StringNotEmpty(opt->footer) && opt->urlmode == HTS_URLMODE_KEEP_ORIGINAL)
    return hts_write_and_close(fp, body);
  if (is_javascript_mime_type(r->contenttype))
    kind = HTS_MARK_SCRIPT;
  else if (hts_streq_ci(r->contenttype, "text/css"))
    kind = HTS_MARK_STYLE;
  /* only a file opened as HTML reads a meta */
  else if (!parsed && hts_streq_ci(r->contenttype, "text/html") &&
           ishtml(opt, save) == 1)
    kind = HTS_MARK_HTML;
  else
    return hts_write_and_close(fp, body);
  if (kind == HTS_MARK_SCRIPT && !hts_isCharsetUTF8(r->charset)) {
    hts_boolean failed;
    char *utf8 = hts_charset_script_to_utf8(r->charset, body, &failed);
    hts_boolean written;
    int last_errno;

    if (utf8 == NULL) {
      if (failed)
        hts_log_print(opt, LOG_DEBUG,
                      "%s: not converted from %s to UTF-8, saved as served",
                      save, r->charset);
      return hts_write_and_close(fp, body);
    }
    written = hts_write_and_close(fp, hts_span_of(utf8));
    last_errno = errno;
    freet(utf8);
    errno = last_errno;
    return written;
  }
  if (!hts_charset_mark(kind, r->charset, body, &at, HTS_BUF(mark)))
    return hts_write_and_close(fp, body);
  return hts_write_marked_and_close(fp, body, at, hts_span_of(mark));
}

/* Flush the parsed HTML output buffer to disk. */
void hts_finish_html_file(httrackp *opt, cache_back *cache, htsblk *r,
                          FILE **fp, hts_span html, const char *adr,
                          const char *fil, const char *save) {
  file_notify(opt, adr, fil, save, 1, 1, r->notmodified);
  hts_changes_html(opt, cache, r, adr, fil, save);
  *fp = filecreate(&opt->state.strc, save);
  if (*fp) {
    const hts_boolean written =
        hts_write_reply_and_close(opt, r, *fp, html, save, HTS_TRUE);

    *fp = NULL;
    if (!written) {
      const int fcheck = check_fatal_io_errno();

      if (fcheck)
        hts_store_release_int(&opt->state.exit_xh, -1);
      if (opt->log) {
        hts_log_print(opt, LOG_ERROR | LOG_ERRNO,
                      "Unable to write HTML file %s", save);
        if (fcheck)
          hts_log_print(opt, LOG_ERROR, "* * Fatal write error, giving up");
      }
    }
    if (strnotempty(r->lastmodified))
      hts_stamp_filetime(opt, save, r->lastmodified);
  } else {
    int fcheck = check_fatal_io_errno();

    hts_owned_withdraw(opt, save); /* what lies there is not this page */
    if (fcheck)
      hts_io_fatal_abort(opt);
    hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "Unable to save file %s", save);
    if (fcheck)
      hts_log_print(opt, LOG_ERROR, "* * Fatal write error, giving up");
  }
}

hts_boolean hts_scan_token(char **ptr, char *dest, size_t destsize) {
  char *a = *ptr;
  /* the token's real length, which may exceed the room */
  const size_t len = strcspn(a, HTS_REALSPACES);
  hts_boolean fit;

  assertf(destsize != 0);
  fit = hts_span_copy(hts_span_at(a, len), dest, destsize);
  a += len;
  a += strspn(a, HTS_REALSPACES);
  *ptr = a;
  return fit;
}

/* Read the 16-bit code unit at byte offset 'i' of 'src'. */
static unsigned int ucs2_unit(const unsigned char *src, size_t i,
                              hts_boolean swap) {
  return swap ? src[i] + (src[i + 1] << 8) : (src[i] << 8) + src[i + 1];
}

/* Decode the code point at byte offset *i and step past it. A surrogate that
   is not half of a pair, or a dangling last byte, becomes U+FFFD and sets
   *lone when the former. */
static hts_UCS4 utf16_next(hts_span src, size_t *i, hts_boolean swap,
                           hts_boolean *lone) {
  unsigned int hi;

  if (src.len - *i < 2) {
    *i = src.len;
    return 0xFFFD;
  }
  hi = ucs2_unit((const unsigned char *) src.p, *i, swap);
  *i += 2;
  if (hi < 0xD800 || hi > 0xDFFF)
    return hi;
  if (hi <= 0xDBFF && src.len - *i >= 2) {
    const unsigned int lo = ucs2_unit((const unsigned char *) src.p, *i, swap);

    if (lo >= 0xDC00 && lo <= 0xDFFF) {
      *i += 2;
      return 0x10000 + ((hi - 0xD800) << 10) + (lo - 0xDC00);
    }
  }
  *lone = HTS_TRUE;
  return 0xFFFD;
}

hts_boolean hts_utf16_looks_like_text(hts_span src, hts_boolean swap) {
  size_t suspicious = 0;
  size_t ascii = 0;
  size_t i;

  for (i = 0; i < src.len;) {
    hts_boolean lone = HTS_FALSE;
    const hts_UCS4 cp = utf16_next(src, &i, swap, &lone);

    /* Random units land here about 13% of the time, text almost never. */
    if (lone ||
        (cp < 0x20 && cp != '\t' && cp != '\n' && cp != '\f' && cp != '\r') ||
        (cp >= 0xE000 && cp <= 0xF8FF) || cp >= 0xF0000 ||
        (cp >= 0xFDD0 && cp <= 0xFDEF) || (cp & 0xFFFE) == 0xFFFE)
      suspicious++;
    else if (cp >= 0x20 && cp <= 0x7E)
      ascii++;
  }
  return ascii >= 4 && suspicious <= src.len / 200 ? HTS_TRUE : HTS_FALSE;
}

hts_boolean hts_utf16_bom_converts(hts_span src, const unsigned int *map,
                                   hts_boolean *swap) {
  const unsigned char *const u = (const unsigned char *) src.p;
  const hts_boolean bom = src.len >= 2 && ((u[0] == 0xff && u[1] == 0xfe) ||
                                           (u[0] == 0xfe && u[1] == 0xff));

  *swap = bom && u[0] == 0xff ? HTS_TRUE : HTS_FALSE;
  /* A NUL-heavy body converts as before, any other must read as text. */
  return bom && (map[0] > src.len / 10 || hts_utf16_looks_like_text(src, *swap))
             ? HTS_TRUE
             : HTS_FALSE;
}

/* Does charset, a Content-Type label, make src UTF-16 although it opens with
   no byte order mark? Browsers then decode it so, whatever its bytes. *swap
   is set on a yes only, true for little-endian. charset may be NULL. */
static hts_boolean utf16_declared(hts_span src, const char *charset,
                                  hts_boolean *swap) {
  const unsigned char *const u = (const unsigned char *) src.p;
  const hts_boolean bom16 = src.len >= 2 && ((u[0] == 0xff && u[1] == 0xfe) ||
                                             (u[0] == 0xfe && u[1] == 0xff));
  const hts_boolean bom8 =
      src.len >= 3 && u[0] == 0xef && u[1] == 0xbb && u[2] == 0xbf;
  const hts_wide_label label = hts_charset_wide_label(charset);

  if (bom16 || bom8 ||
      (label != HTS_WIDE_UTF16_BE && label != HTS_WIDE_UTF16_LE))
    return HTS_FALSE;
  *swap = label == HTS_WIDE_UTF16_LE ? HTS_TRUE : HTS_FALSE;
  return HTS_TRUE;
}

char *hts_ucs2_to_utf8(hts_span src, hts_boolean swap, size_t *outsize) {
  /* Signed and wide, because three bytes per unit overflows a 32-bit size_t. */
  LLint total = 0;
  hts_boolean lone = HTS_FALSE;
  size_t i;
  size_t offs = 0;
  char *dest;
  hts_buf out;

  /* Sized exactly, because one UTF-16 unit can take three UTF-8 bytes. */
  for (i = 0; i < src.len;) {
    char seq[8];

    total +=
        (LLint) hts_writeUTF8(utf16_next(src, &i, swap, &lone), HTS_BUF(seq));
  }
  if (!hts_inmem_size_fits(total + 1)) {
    return NULL;
  }
  dest = (char *) malloct((size_t) total + 1);
  if (dest == NULL) {
    return NULL;
  }
  out = hts_buf_at(dest, (size_t) total + 1);
  for (i = 0; i < src.len;) {
    offs += hts_writeUTF8(utf16_next(src, &i, swap, &lone),
                          hts_buf_skip(out, offs));
  }
  assertf(offs == (size_t) total);
  dest[offs] = '\0';
  *outsize = offs;
  return dest;
}

/* does it look like XML ? (SVG et al.) */
static int look_like_xml(const char *s) {
  return strncmp(s, "<?xml", 5) == 0
    || strncmp(s, "<!-- ", 5) == 0
    || strncmp(s, "<svg ", 5) == 0
    ;
}

/* --max-time counts from this reading. */
static hts_mono mirror_start;

void hts_mirror_clock_start(void) {
  HTS_STAT.stat_timestart = time_local();
  mirror_start = hts_mono_now();
}

TStamp hts_mirror_elapsed_ms(void) {
  return hts_mono_diff_ms(hts_mono_now(), mirror_start);
}

/* Seconds since local midnight, or 0 if the local time is unavailable. */
static TStamp seconds_since_midnight(void) {
  TStamp tl = 0;
  struct tm tmv;

  if (hts_localtime(time(NULL), &tmv)) {
    tl += tmv.tm_sec;
    tl += tmv.tm_min * 60;
    tl += tmv.tm_hour * 60 * 60;
  }
  return tl;
}

/* Start the stat timers of the shell and of the stat/track files. */
static void mirror_stat_timers_start(const httrackp *opt,
                                     TStamp *last_info_shell,
                                     TStamp *makestat_time) {
  if (opt->shell) {
    *last_info_shell = HTS_STAT.stat_timestart;
  }
  if ((opt->makestat) || (opt->maketrack)) {
    *makestat_time = HTS_STAT.stat_timestart;
  }
}

// Début de httpmirror, robot
// url1 peut être multiple
/* Write httpmirror()'s verdict to both the caller's out-parameter and the opt,
   where hts_mirror_completed() can still read it after the call returns. */
static void set_mirror_completed(httrackp *opt, hts_boolean *completed_out,
                                 hts_boolean completed) {
  *completed_out = completed;
  hts_mutexlock(&opt->state.lock);
  opt->mirror_completed = completed;
  hts_mutexrelease(&opt->state.lock);
}

const char *hts_urllist_load(const char *path, char **buff, size_t *size,
                             hts_buf errbuf) {
  const LLint fs = fsize_utf8(path);
  const char *err = NULL;

  *buff = NULL;
  *size = 0;
  if (fs < 0) {
    /* fsize() hides the cause; redo stat() for a precise errno (#49) */
    STRUCT_STAT st;
    err = STAT(path, &st) != 0 ? hts_strerror(errno, errbuf)
                               : "not a regular file";
  } else if ((*size = llint_to_size_t(fs)) == (size_t) -1) {
    err = "file too large";
  } else {
    FILE *fp = FOPEN(path, "rb");

    if (fp == NULL) {
      err = hts_strerror(errno, errbuf);
    } else {
      *buff = malloct(*size + 1);
      if (*buff == NULL) {
        err = "out of memory";
      } else if (!hts_fread_exact(*buff, *size, fp)) {
        freet(*buff);
        err = "read error";
      } else {
        (*buff)[*size] = '\0';
      }
      fclose(fp);
    }
  }
  if (err != NULL)
    *size = 0;
  return err;
}

hts_urllist_status hts_urllist_next(hts_span buff, size_t *pos,
                                    char line[HTS_URLLIST_LINE_SIZE]) {
  int adv;
  hts_boolean cut;
  size_t term;

  if (*pos >= buff.len)
    return HTS_URLLIST_END;
  cut = binput_line(buff.p + *pos, buff.p + buff.len,
                    hts_buf_at(line, HTS_URLMAXSIZE + 1), &adv);
  /* the byte it stopped on, past any CR it dropped */
  term = *pos + (size_t) adv - 1;
  *pos = term + 1;
  /* an embedded NUL ends the read too, and half a URL is not one */
  if (term < buff.len && buff.p[term] == '\0') {
    *pos += hts_span_find(hts_span_skip(buff, *pos), '\n') + 1;
    return HTS_URLLIST_NUL;
  }
  /* a clipped URL is a different URL */
  return cut ? HTS_URLLIST_LONG : HTS_URLLIST_LINE;
}

/* Read old.lst's next "[path]" line. Return HTS_FALSE when it is cut,
   malformed, absolute, escaping or too long, which filenote() never writes. */
static hts_boolean old_lst_entry(httrackp *opt, hts_span lst, size_t *pos,
                                 hts_buf line, hts_buf file) {
  const size_t root = StringLength(opt->path_html);
  int adv;
  const hts_boolean cut =
      binput_line(lst.p + *pos, lst.p + lst.len, line, &adv);
  size_t len;

  if (adv <= 0) { // a line past INT_MAX bytes: stop walking
    *pos = lst.len;
    return HTS_FALSE;
  }
  *pos += (size_t) adv;
  len = strlen(line.p);
  if (cut || len < 3 || line.p[0] != '[' || line.p[len - 1] != ']' ||
      line.p[1] == '/' || line.p[1] == '\\')
    return HTS_FALSE;
  if (root >= file.size || len - 2 >= file.size - root)
    return HTS_FALSE;
  memcpy(file.p, StringBuff(opt->path_html), root);
  memcpy(file.p + root, line.p + 1, len - 2);
  file.p[root + len - 2] = '\0';
  /* a ".." or drive prefix would walk the purge out of the mirror */
  if (!hts_path_is_relative_contained(file.p + root))
    return HTS_FALSE;
  return HTS_TRUE;
}

/* Cuts file, of length *len, to its parent directory. Returns HTS_FALSE when
   that parent is not strictly inside the first root bytes, path_html. */
static hts_boolean chop_to_parent(char *file, size_t root, size_t *len) {
  size_t n = *len;

  while (n > root && file[n - 1] != '/' && file[n - 1] != '\\')
    n--;
  while (n > root && (file[n - 1] == '/' || file[n - 1] == '\\'))
    n--; // a run of separators, as in "a//b", is one
  if (n <= root)
    return HTS_FALSE;
  file[n] = '\0';
  *len = n;
  return HTS_TRUE;
}

/* Decodes a rule into dest as the parser decodes a crawled link: the part
   before any '?', so "%41" and "%20" match the "A" and space a link holds.
   Returns HTS_FALSE if it does not fit in dest. */
static hts_boolean filter_rule_decode_(const char *rule, hts_buf dest) {
  char BIGSTK path[HTS_FILTER_MAXLEN * 3 + 1], dec[sizeof(path)];
  const char *const query = rule + strcspn(rule, "?");
  const size_t plen = (size_t) (query - rule);
  size_t len;

  if (!hts_buf_put_span(HTS_BUF(path), hts_span_at(rule, plen)))
    return HTS_FALSE;
  len = strlen(unescape_http_unharm(dec, sizeof(dec), path, 1 | 2));
  if (strlen(query) >= dest.size || len >= dest.size - strlen(query))
    return HTS_FALSE;
  memcpy(dest.p, dec, len);
  memcpy(dest.p + len, query, strlen(query) + 1);
  return HTS_TRUE;
}

/* The jar whose records can win over a bundle's: the -%K file, or the
   project's cookies.txt. NULL under -b0. */
static const char *bundle_jar_file(httrackp *opt, char buff[CATBUFF_SIZE]) {
  if (!opt->accept_cookie)
    return NULL;
  if (strnotempty(StringBuff(opt->cookies_file)))
    return StringBuff(opt->cookies_file);
  if (!hts_fpath_join(hts_buf_at(buff, CATBUFF_SIZE), StringBuff(opt->path_log),
                      "cookies.txt"))
    abortLog("cookie jar path too long");
  return buff;
}

/* The scheme to put before a start URL: "http:" before "//host", "http://"
   when it has none, else "". */
static const char *seed_scheme(const char *url) {
  if (strncmp(url, "//", 2) == 0)
    return "http:";
  url = hts_typed_url_start(url);
  return !link_has_authority(url) || strncmp(url, "//", 2) == 0 ? "http://"
                                                                : "";
}

/* Append one start URL and its newline, defaulting to http://. */
static void seed_append(htsbuff *primarybuff, const char *url) {
  htsbuff_cat(primarybuff, seed_scheme(url));
  htsbuff_cat(primarybuff, url);
  htsbuff_cat(primarybuff, "\n");
}

/* Load the login bundles, and add their url lines to the start URLs in
 *primary, which grows. HTS_FALSE after saying why the run must stop. */
static hts_boolean bundle_start(httrackp *opt, char **primary,
                                htsbuff *primarybuff) {
  char err[1024];
  char jarbuff[CATBUFF_SIZE];
  const char *extra;
  size_t room = 0;
  size_t i;

  if (!hts_bundle_load_all(opt, bundle_jar_file(opt, jarbuff), HTS_BUF(err))) {
    hts_log_print(opt, LOG_ERROR, "Login bundle: %s", err);
    fprintf(stderr, "Login bundle: %s\n", err);
    return HTS_FALSE;
  }
  for (i = 0; (extra = hts_bundle_url(opt, i)) != NULL; i++)
    room += strlen(extra) + sizeof("http://\n");
  if (room != 0) {
    char *const grown =
        room < (size_t) -1 - primarybuff->cap
            ? (char *) realloct(*primary, primarybuff->cap + room)
            : NULL;

    if (grown == NULL) {
      printf("PANIC! : Not enough memory [%d]\n", __LINE__);
      return HTS_FALSE;
    }
    *primary = primarybuff->buf = grown;
    primarybuff->cap += room;
  }
  for (i = 0; (extra = hts_bundle_url(opt, i)) != NULL; i++) {
    seed_append(primarybuff, extra);
  }
  return HTS_TRUE;
}

/* Copy the mirror-wide fields of base, then set the per-link ones. */
static void mirror_module_str(htsmoduleStruct *str, const htsmoduleStruct *base,
                              char *err_msg, int numero_passe, htsblk *r) {
  const lien_url *const link = base->opt->liens[*base->ptr_];

  *str = *base;
  err_msg[0] = '\0';
  str->err_msg = err_msg;
  str->filename = link->sav;
  str->mime = r->contenttype;
  str->url_host = link->adr;
  str->url_file = link->fil;
  str->size = (int) r->size;
  str->numero_passe = numero_passe;
}

/* Copy the mirror-wide fields of base, then set the per-link ones. */
static void mirror_module_stre(htsmoduleStructExtended *stre,
                               const htsmoduleStructExtended *base, htsblk *r,
                               int *error, hts_errpage *store_errpage,
                               hts_boolean *cancelled, hts_fetch_end *end) {
  *stre = *base;
  stre->r_ = r;
  stre->error_ = error;
  stre->store_errpage_ = store_errpage;
  stre->cancelled_ = cancelled;
  stre->end_ = end;
}

/* Load a body that was saved straight to disk, so it can be parsed.
   Returns HTS_TRUE when r holds the file. */
static hts_boolean load_body_from_disk(httrackp *opt, int ptr, htsblk *r,
                                       hts_errpage store_errpage) {
  if (!may_be_hypertext_mime(opt, r->contenttype, heap_fil(opt, ptr)) ||
      heap_at(opt, ptr)->depth <= 0 || r->adr != NULL || r->size <= 0 ||
      store_errpage || heap_sav(opt, ptr)[0] == '\0') {
    return HTS_FALSE;
  }
  r->adr = readfile2_inmem(heap_sav(opt, ptr), &r->size);
  if (r->adr != NULL) {
    hts_log_print(opt, LOG_INFO,
                  "File successfully loaded for parsing: %s%s (%d bytes)",
                  adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr),
                  (int) r->size);
  } else {
    hts_log_print(opt, LOG_ERROR, "File could not be loaded for parsing: %s%s",
                  adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
  }
  return r->adr != NULL;
}

/* Store the filter rules of the start list url1 and append its URLs to
   primarybuff. HTS_FALSE when memory runs out. */
static hts_boolean seed_parse_args(httrackp *opt, char *url1,
                                   htsbuff *primarybuff, int *filptr) {
  char *a = url1;

  while (*a) {
    int joker = 0;

    // only a leading + or - makes a token a filter rule; anything else is a
    // URL
    if (*a == '+')
      joker = 1;
    else if (*a == '-')
      joker = 1;

    if (joker) { // a filter rule
      /* sized off the rule cap, as the array and matcher are (#1288) */
      char BIGSTK tempo[HTS_FILTER_MAXLEN + 1];
      char BIGSTK raw[HTS_FILTER_MAXLEN * 3 + 1];
      int type;
      int plus = 0;

      if (*a == '+') { // the accept field
        type = 1;
        plus = 1;
        a++;
      } else if (*a == '-') { // the forbidden[] field
        type = 0;
        a++;
      } else { // dead: joker is set only for '+' or '-'
        type = 1;
      }

      /* one under the cap: the sign is prepended into `rule` below, and the
         spare byte is the dead branch's trailing '*' */
      if (!hts_scan_token(&a, raw, sizeof(raw)) ||
          !filter_rule_decode_(raw, HTS_BUF_N(tempo, sizeof(tempo) - 1))) {
        /* on the console too: the user who typed it may have no log open */
        printf("Filter rule longer than %d bytes, ignored: %c%.64s...\n",
               (int) HTS_FILTER_MAXLEN, type ? '+' : '-', raw);
        hts_log_print(opt, LOG_WARNING,
                      "Filter rule longer than %d bytes, ignored: %c%.64s...",
                      (int) HTS_FILTER_MAXLEN, type ? '+' : '-', raw);
        continue;
      }

      // skip a sign with nothing after it
      if (strnotempty(tempo)) {
        if ((plus == 0) && (type == 1)) {
          if (hts_lastchar(tempo) != '*') {
            strcatbuff(tempo, "*");
          }
        }
        {
          /* the sign, whatever tempo holds, and the NUL */
          char BIGSTK rule[sizeof(tempo) + 1];
          htsbuff fb = htsbuff_array(rule);

          htsbuff_cpy(&fb, type ? "+" : "-");
          htsbuff_cat(&fb, tempo);
          /* bumps filptr when stored, and logs a drop */
          (void) !filters_insert(opt, *filptr, rule);
        }

        if (!filters_grow(opt, 1)) {
          return HTS_FALSE;
        }
      }

    } else { // a plain URL
      char BIGSTK url[HTS_URLMAXSIZE * 2];

      if (!hts_scan_token(&a, url, sizeof(url))) {
        printf("URL longer than %d bytes, ignored: %.64s...\n",
               (int) (sizeof(url) - 1), url_nologin(opt, url));
        hts_log_print(opt, LOG_WARNING,
                      "URL longer than %d bytes, ignored: %.64s...",
                      (int) (sizeof(url) - 1), url_nologin(opt, url));
        continue;
      }

      seed_append(primarybuff, url);
    }
  }
  return HTS_TRUE;
}

/* --why: print which filter rule decides for the URL. */
static void mirror_why(httrackp *opt, char **filters, int filptr) {
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  lien_adrfil af;

  char BIGSTK typed[HTS_URLMAXSIZE * 2];

  snprintf(typed, sizeof(typed), "%s%s", seed_scheme(StringBuff(opt->why_url)),
           StringBuff(opt->why_url));
  // a typed login reads up to the last '@' before the first '/'
  if (!hts_escape_typed_login(typed, HTS_BUF(url)))
    strcpybuff(url, typed);
  if (ident_url_absolute(url, &af) < 0) {
    printf("--why: unable to parse URL %s" LF,
           adr_nologin(opt, StringBuff(opt->why_url)));
  } else {
    char *const query = af.fil + strcspn(af.fil, "?");
    char BIGSTK path[sizeof(af.fil)];
    int jokDepth = 0;

    /* decode the path as the parser decodes a crawled link */
    const char c = *query;
    *query = '\0';
    unescape_http_unharm(path, sizeof(path), af.fil, 1 | 2);
    *query = c;
    strcatbuff(path, query);
    strcpybuff(af.fil, path);
    const int jok =
        filters_match_url(filters, filptr, af.adr, af.fil, &jokDepth);

    if (jok > 0)
      printf("%s: accepted by rule #%d (%s)" LF, url_nologin(opt, url),
             jokDepth + 1, filters[jokDepth]);
    else if (jok < 0)
      printf("%s: rejected by rule #%d (%s)" LF, url_nologin(opt, url),
             jokDepth + 1, filters[jokDepth]);
    else
      printf("%s: no filter rule matches; the wizard decides "
             "(same-site links are followed by default)" LF,
             url_nologin(opt, url));
  }
}

/* Append the URLs of the -%L list to primarybuff. HTS_FALSE when a line named
   a login bundle that was refused. */
static hts_boolean seed_append_filelist(httrackp *opt, htsbuff *primarybuff) {
  hts_boolean bundles_ok = HTS_TRUE;
  char *filelist_buff = NULL;
  size_t filelist_sz = 0;
  char filelist_errbuf[HTS_STRERROR_SIZE];
  const char *const filelist_err =
      hts_urllist_load(StringBuff(opt->filelist), &filelist_buff, &filelist_sz,
                       HTS_BUF(filelist_errbuf));

  if (filelist_buff != NULL) {
    size_t filelist_ptr = 0;
    int n = 0;
    int lineno = 0;
    char BIGSTK line[HTS_URLLIST_LINE_SIZE];
    const char *bundle_why;
    hts_urllist_status status;
    const hts_span list = hts_span_at(filelist_buff, filelist_sz);

    while ((status = hts_urllist_next(list, &filelist_ptr, line)) !=
           HTS_URLLIST_END) {
      lineno++;
      if (status == HTS_URLLIST_NUL) {
        hts_log_print(opt, LOG_WARNING,
                      "\"%s\", line %d: URL contains a NUL byte, ignored",
                      StringBuff(opt->filelist), lineno);
        continue;
      }
      if (status == HTS_URLLIST_LONG) {
        hts_log_print(opt, LOG_WARNING,
                      "\"%s\", line %d: URL longer than %d bytes, ignored",
                      StringBuff(opt->filelist), lineno, HTS_URLMAXSIZE);
        continue;
      }
      if (hts_is_quoted(hts_span_of(line))) {
        hts_log_print(
            opt, LOG_ERROR, "\"%s\", line %d: \"%s is quoted, ignored",
            StringBuff(opt->filelist), lineno, adr_nologin(opt, line + 1));
        continue;
      }
      bundle_why = hts_bundle_take(opt, line);
      if (bundle_why != NULL) {
        hts_log_print(opt, LOG_ERROR, "\"%s\", line %d: %s",
                      StringBuff(opt->filelist), lineno, bundle_why);
        fprintf(stderr, "\"%s\", line %d: %s\n", StringBuff(opt->filelist),
                lineno, bundle_why);
        bundles_ok = HTS_FALSE;
        continue;
      }
      if (line[0]) {
        char BIGSTK typed[HTS_URLLIST_LINE_SIZE * 3];

        // sized so the escape cannot clip
        (void) hts_escape_typed_login(line, HTS_BUF(typed));
        n++;
        seed_append(primarybuff, typed);
      }
    }
    hts_log_print(opt, LOG_NOTICE, "%d links added from %s", n,
                  StringBuff(opt->filelist));

    // Free buffer
    freet(filelist_buff);
  } else {
    hts_log_print(opt, LOG_ERROR, "Could not include URL list \"%s\": %s",
                  StringBuff(opt->filelist), filelist_err);
  }
  return bundles_ok;
}

/* Queue the --sitemap probe for the first start URL in primary. */
static void seed_sitemap(httrackp *opt, const char *primary) {
  char BIGSTK first[HTS_URLMAXSIZE * 2];
  const char *const eol = strchr(primary, '\n');
  const size_t len = eol != NULL ? (size_t) (eol - primary) : 0;

  const char *const seed =
      hts_buf_put_span(HTS_BUF(first), hts_span_at(primary, len)) ? first : "";

  hts_sitemap_seed(opt, seed);
}

/* Wait for the -GN start time, then restart the mirror clocks. */
static void mirror_wait_start_time(httrackp *opt, struct_back *sback,
                                   TStamp *last_info_shell,
                                   TStamp *makestat_time) {
  int rollover = 0;
  int ok = 0;

  if (seconds_since_midnight() > opt->waittime) // wait for midnight first
    rollover = 1;

  opt->state._hts_in_html_parsing = 5;
  do {
    const TStamp tl = seconds_since_midnight();

    if (rollover) {
      if (tl <= opt->waittime)
        rollover = 0;
    } else {
      if (tl > opt->waittime)
        ok = 1; // ok!
    }

    {
      int r;

      const int wait = (int) (opt->waittime - tl + (rollover ? 24 * 3600 : 0));

      r = RUN_CALLBACK7(opt, loop, sback->lnk, sback->count, 0, 0,
                        opt->lien_tot, wait, NULL);
      if (!r || hts_stop_requested(opt)) {
        hts_note_stop(&opt->state.exit_xh);
        ok = 1;
      } else
        Sleep(100);
    }

  } while (!ok);
  opt->state._hts_in_html_parsing = 0;

  hts_mirror_clock_start();
  mirror_stat_timers_start(opt, last_info_shell, makestat_time);
}

/* Reset r for the next link, with the request settings of opt. The strings a
   front end may rewrite are copied into own. */
static void mirror_request_init(httrackp *opt, htsblk *r, char *loc,
                                hts_slot_strings *own) {
  hts_init_htsblk(r);
  r->location = loc; // for a 3xx
  // copy the proxy settings
  if ((r->req.proxy.active = opt->proxy.active)) {
    if (StringBuff(opt->proxy.bindhost) != NULL)
      r->req.proxy.bindhost = StringBuff(opt->proxy.bindhost);
    if (StringBuff(opt->proxy.name) != NULL)
      r->req.proxy.name = StringBuff(opt->proxy.name);
    r->req.proxy.port = opt->proxy.port;
  }
  hts_slot_strings_take(opt, own, &r->req);
  r->req.referer = StringBuff(opt->referer);
  r->req.from = StringBuff(opt->from);
  r->req.headers = StringBuff(opt->headers);
}

/* Skip the cancelled links, and those done in the background, from ptr on.
   Returns the first link left to fetch, or lien_tot. */
static int mirror_skip_ready(httrackp *opt, int ptr) {
  while (ptr < opt->lien_tot && (heap_at(opt, ptr)) &&
         ((((heap_fil(opt, ptr) != NULL) ? (heap_fil(opt, ptr)) : (" "))[0] ==
           '\0') ||
          ((heap_at(opt, ptr)->pass2 == -1)))) { // cancelled, or empty path
    if (heap_at(opt, ptr) != NULL && heap_at(opt, ptr)->pass2 == -1) {
      hts_log_print(
          opt, LOG_DEBUG, "link #%d is ready, skipping: %s%s..", ptr,
          ((heap_adr(opt, ptr) != NULL) ? adr_nologin(opt, heap_adr(opt, ptr))
                                        : (" ")),
          ((heap_fil(opt, ptr) != NULL) ? (heap_fil(opt, ptr)) : (" ")));
    } else {
      hts_log_print(
          opt, LOG_DEBUG, "link #%d seems ready, skipping: %s%s..", ptr,
          ((heap_adr(opt, ptr) != NULL) ? adr_nologin(opt, heap_adr(opt, ptr))
                                        : (" ")),
          ((heap_fil(opt, ptr) != NULL) ? (heap_fil(opt, ptr)) : (" ")));
    }
    // remove from stats
    if (heap_at(opt, ptr)->pass2 == -1) {
      HTS_STAT.stat_background--;
    }
    ptr++;
  }
  return ptr;
}

/* Retype a body whose MIME type lies, such as text/html served with a
   Content-Disposition naming foo.jpg. HTS_TRUE once retyped, so the URL
   cannot bring the old type back. */
static hts_boolean fix_bogus_mime(httrackp *opt, int ptr, htsblk *r) {
  if (r->statuscode == HTTP_OK) { // OK, or a 304 in the background
    if (r->adr) {                 // Written file
      // Buggy SVG (Smiling Spectre)
      if (strcmp(r->contenttype, "image/svg+xml") == 0 &&
          !look_like_xml(r->adr)) {
        // patch it
        strcpybuff(r->contenttype, "application/octet-stream");
        return HTS_TRUE;
      } else if (is_hypertext_mime(opt, r->contenttype, heap_fil(opt, ptr)) &&
                 /* a declared script or style sheet keeps its type */
                 !is_javascript_mime_type(r->contenttype) &&
                 !hts_streq_ci(r->contenttype, "text/css")
                 /* NO - real media is real media, not HTML */
                 /*|| (may_be_hypertext_mime(r->contenttype, heap_fil(opt, ptr))
                    && (r->adr) ) */
                 /* Is real media, .. */
      ) {
        if (strnotempty(r->cdispo)) {         // Content-disposition set!
          if (ishtml(opt, heap_sav(opt, ptr)) == 0) { // not HTML
            // patch it!
            strcpybuff(r->contenttype, "application/octet-stream");
            return HTS_TRUE;
          }
        }
      }
    }
  }
  return HTS_FALSE;
}

/* Type an untyped script or sheet by its loading element, never its URL.
   An error answer or a body found binary keeps its type. */
static void type_untyped_body(httrackp *opt, int ptr, htsblk *r,
                              hts_boolean is_binary) {
  if (is_binary || !HTTP_IS_OK(r->statuscode))
    return;
  if (!hts_streq_ci(r->contenttype, HTS_UNKNOWN_MIME) &&
      (!may_unknown(opt, r->contenttype) ||
       may_be_hypertext_mime__(r->contenttype)))
    return;
  switch (heap_at(opt, ptr)->fetch.dest) {
  case HTS_FETCH_DEST_SCRIPT:
    strcpybuff(r->contenttype, "text/javascript");
    break;
  case HTS_FETCH_DEST_STYLE:
    strcpybuff(r->contenttype, "text/css");
    break;
  default:
    break;
  }
}

/* Re-encode the UTF-16 body of r as UTF-8 and label it so, with a UTF-8 byte
   order mark in front when add_bom. On no memory, fail the page as
   http_xfread1() does. */
static void body_utf16_to_utf8(httrackp *opt, int ptr, htsblk *r,
                               hts_boolean swap, hts_boolean add_bom,
                               int *error) {
  size_t new_size = 0;
  char *new_adr = hts_ucs2_to_utf8(hts_blk_body(r), swap, &new_size);

  if (new_adr != NULL && add_bom) {
    char *const marked = hts_inmem_size_fits((LLint) new_size + 4)
                             ? (char *) malloct(new_size + 4)
                             : NULL;

    if (marked != NULL) {
      memcpy(marked, "\xEF\xBB\xBF", 3);
      memcpy(marked + 3, new_adr, new_size + 1);
      new_size += 3;
    }
    freet(new_adr);
    new_adr = marked;
  }
  if (new_adr == NULL) {
    hts_log_print(opt, LOG_ERROR,
                  "Not enough memory to convert %s%s from UTF-16 to UTF-8",
                  adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
    r->statuscode = STATUSCODE_INVALID;
    strcpybuff(r->msg, "Not enough memory");
    *error = 1;
    return;
  }
  hts_log_print(opt, LOG_WARNING,
                "File %s%s converted from UTF-16 to UTF-8 (old "
                "size: %d bytes, new size: %d bytes)",
                adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr),
                (int) r->size, (int) new_size);
  freet(r->adr);
  r->adr = new_adr;
  r->size = (LLint) new_size;
  strcpybuff(r->charset, "utf-8");
}

/* Does body open with <!doctype html or <html, past a UTF-8 BOM and blanks? */
static hts_boolean body_opens_as_html(hts_span body) {
  static const char *const starts[] = {"<!doctype html", "<html"};
  size_t i;

  if (hts_span_starts_with(body, hts_span_of("\xef\xbb\xbf")))
    body = hts_span_skip(body, 3);
  body = hts_span_trim(body, HTS_HTML_SPACES, "");
  for (i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) {
    const hts_span start = hts_span_of(starts[i]);
    const hts_span rest = hts_span_skip(body, start.len);

    if (hts_span_starts_with_ci(body, start) && rest.len != 0 &&
        (rest.p[0] == '>' || hts_is_html_space((unsigned char) rest.p[0])))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

hts_boolean hts_body_guessed_binary(hts_span body, const unsigned int *map,
                                    const char *contenttype) {
  hts_boolean swap;

  if (hts_utf16_bom_converts(body, map, &swap))
    return HTS_FALSE;
  /* Visitor text can fill a page with control bytes, so its start decides. */
  if (is_html_mime_type(contenttype) && body_opens_as_html(body))
    return HTS_FALSE;
  /* NULs also count with no server type, or the NUL replacement corrupts an
     untyped binary (#1415). */
  return map_looks_binary(map, body.len) ||
                 (map[0] > body.len / 100 && map[0] > 10 &&
                  hts_streq_ci(contenttype, HTS_UNKNOWN_MIME))
             ? HTS_TRUE
             : HTS_FALSE;
}

void hts_blk_replace_nuls(htsblk *r, hts_boolean media_list) {
  const char with = media_list ? ' ' : '\x7f';
  LLint i;

  if (r->adr == NULL)
    return;
  for (i = 0; i < r->size; i++) {
    if (r->adr[i] == '\0')
      r->adr[i] = with;
  }
}

/* Normalize the bytes of a hypertext body: convert UTF-16 to UTF-8, retype a
   binary one, and replace the NULs the parser cannot handle. A binary guess on
   a former page sets opt->links_unqueued. Returns is_binary, or HTS_TRUE when
   the body turns out binary. */
static hts_boolean normalize_body_chars(httrackp *opt, cache_back *cache,
                                        int ptr, htsblk *r,
                                        hts_boolean is_binary, int *error) {
  const hts_boolean hypertext =
      is_hypertext_mime(opt, r->contenttype, heap_fil(opt, ptr)) ? HTS_TRUE
                                                                 : HTS_FALSE;
  hts_boolean ucs2_swap;

  if (r->adr == NULL || r->size <= 0)
    return is_binary;
  if (HTTP_IS_OK(r->statuscode) &&
      (hypertext ||
       may_be_hypertext_mime(opt, r->contenttype, heap_fil(opt, ptr)))) {
    unsigned int map[256];

    map_characters(hts_blk_body(r), &map[0]);
    if (hts_utf16_bom_converts(hts_blk_body(r), map, &ucs2_swap)) {
      body_utf16_to_utf8(opt, ptr, r, ucs2_swap, HTS_FALSE, error);
      /* Browsers read the label alone, and the copy keeps no header; a media
         list has no browser, so only its bytes count. */
    } else if (hypertext &&
               utf16_declared(hts_blk_body(r), r->charset, &ucs2_swap)) {
      body_utf16_to_utf8(opt, ptr, r, ucs2_swap, HTS_TRUE, error);
    } else if (hts_body_guessed_binary(hts_blk_body(r), map, r->contenttype)) {
      is_binary = HTS_TRUE;
      strcpybuff(r->contenttype, "application/octet-stream");
      hts_log_print(opt, LOG_WARNING,
                    "File not parsed, looks like binary: %s%s",
                    adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
      /* A guess, so a former page's links are unread, not gone (#1390). */
      if (hts_link_may_carry_links(opt, cache, heap_adr(opt, ptr),
                                   heap_fil(opt, ptr), heap_sav(opt, ptr)))
        opt->links_unqueued = HTS_TRUE;
    }

    /* the parser reads C strings */
    if (!is_binary && !*error) {
      hts_blk_replace_nuls(
          r, is_link_list_mime(opt, r->contenttype, heap_fil(opt, ptr)));
    }
  } else if (hypertext &&
             utf16_declared(hts_blk_body(r), r->charset, &ucs2_swap)) {
    /* an error page, which -o saves as it is */
    body_utf16_to_utf8(opt, ptr, r, ucs2_swap, HTS_TRUE, error);
  }
  return is_binary;
}

/* Seed a sitemap's <loc> URLs at top level with a full depth budget. */
static void mirror_sitemap_ingest(httrackp *opt, int ptr,
                                  const htsmoduleStruct *str_base,
                                  int numero_passe, htsblk *r) {
  htsmoduleStruct BIGSTK smstr;
  int smptr = ptr;

  smstr = *str_base;
  smstr.numero_passe = numero_passe;
  smstr.ptr_ = &smptr; /* scratch: the ingester retargets the wizard */
  smstr.url_host = heap_adr(opt, ptr);
  smstr.url_file = heap_fil(opt, ptr);
  smstr.mime = r->contenttype;
  /* A link that a page queued first was saved straight to disk. The size
     check bounds the read by the cap. */
  if (r->adr == NULL && HTTP_IS_OK(r->statuscode) &&
      heap_sav(opt, ptr)[0] != '\0' && r->size > 0 &&
      r->size <= HTS_SITEMAP_MAX_BYTES &&
      fsize_utf8(heap_sav(opt, ptr)) == r->size) {
    LLint size = 0;
    char *body = readfile2_inmem(heap_sav(opt, ptr), &size);

    hts_sitemap_ingest(
        opt, &smstr, heap_adr(opt, ptr), heap_fil(opt, ptr),
        hts_span_at(body, body != NULL && size > 0 ? (size_t) size : 0));
    freet(body);
    return;
  }
  /* an error page kept by -o is not the sitemap, so read it as empty */
  hts_sitemap_ingest(opt, &smstr, heap_adr(opt, ptr), heap_fil(opt, ptr),
                     HTTP_IS_OK(r->statuscode) ? hts_blk_body(r)
                                               : hts_span_at(NULL, 0));
}

/* An asset URL on a foreign host that answers an HTML page gets no depth:
   its links are same-host, and would mirror that whole site (#121). */
static void drop_foreign_asset_depth(httrackp *opt, int ptr, const htsblk *r,
                                     hts_boolean is_binary) {
  if (!is_binary && heap_at(opt, ptr)->depth > 0 &&
      is_html_mime_type(r->contenttype) &&
      hts_link_is_foreign_asset(opt, ptr)) {
    hts_log_print(opt, LOG_INFO,
                  "Note: not scanning %s%s, an HTML page on a host foreign "
                  "to %s; mirror it by adding it as a starting URL",
                  /* normalized: a page-supplied link can carry credentials */
                  jump_identification_const(heap_adr(opt, ptr)),
                  heap_fil(opt, ptr),
                  jump_identification_const(
                      heap_at(opt, heap_at(opt, ptr)->precedent)->adr));
    heap_at(opt, ptr)->depth = 0;
  }
}

/* Should the body in r be parsed for links? */
static hts_boolean mirror_should_parse(httrackp *opt, int ptr, const htsblk *r,
                                       hts_boolean is_binary,
                                       hts_errpage store_errpage) {
  return !is_binary &&
         ((is_hypertext_mime(opt, r->contenttype,
                             heap_fil(opt, ptr))) /* Is HTML or Js, .. */
          || (may_be_hypertext_mime(opt, r->contenttype, heap_fil(opt, ptr)) &&
              r->adr != NULL) /* Is real media, .. */
          ) &&
         (heap_at(opt, ptr)->depth > 0)      /* Depth > 0 (recurse depth) */
         && (r->adr != NULL)                 /* HTML Data exists */
         && (r->size > 0)                    /* And not empty */
         && (!store_errpage)                 /* Not an html error page */
         && (heap_sav(opt, ptr)[0] != '\0'); /* Output filename exists */
}

/* With -%T, store the page charset in page_charset: the HTTP one, else the
   meta one, else empty. A UTF-32 label counts as none. */
static void detect_page_charset(httrackp *opt, int ptr, const htsblk *r,
                                hts_buf page_charset) {
  page_charset.p[0] = '\0';
  if (opt->convert_utf8) {
    hts_wide_label wide;

    /* HTTP charset is prioritary over meta; one too long stays unset */
    if (r->charset[0] != '\0' &&
        hts_charset_wide_label(r->charset) != HTS_WIDE_UTF32) {
      (void) !hts_buf_try_cpy(page_charset, r->charset);
    }
    /* Attempt to find a meta charset */
    else if (is_html_mime_type(r->contenttype)) {
      char *charset = hts_getCharsetFromMeta(hts_blk_body(r));

      if (charset != NULL &&
          hts_charset_wide_label(charset) != HTS_WIDE_UTF32) {
        (void) !hts_buf_try_cpy(page_charset, charset);
      }
      freet(charset);
    }
    /* The HTML standard reads a meta UTF-16 label as UTF-8, and a body under
       a header one was converted. */
    wide = hts_charset_wide_label(page_charset.p);
    if (wide == HTS_WIDE_UTF16_BE || wide == HTS_WIDE_UTF16_LE) {
      hts_buf_cpy(page_charset, "utf-8");
    }
    /* Left empty when the document declared none: guessing UTF-8 here
       would break links, and the parser picks its own fallback */
    if (page_charset.p[0] == '\0') {
      hts_log_print(opt, LOG_INFO,
                    "Warning: could not detect encoding for: %s%s",
                    adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
    }
  }
}

/* Should robots_parse() keep a "Disallow: /"? */
static hts_boolean robots_keep_root(const httrackp *opt) {
#ifdef IGNORE_RESTRICTIVE_ROBOTS
  return opt->robots >= HTS_ROBOTS_ALWAYS_STRICT;
#else
  (void) opt;
  return HTS_TRUE;
#endif
}

/* Read the rules of a fetched robots.txt, and pass on its sitemaps. */
static void mirror_robots_txt(httrackp *opt, int ptr, robots_wizard *robots,
                              const htsblk *r) {
  char BIGSTK sitemaps[8192];

  sitemaps[0] = '\0';
  if (r->adr) {
    char BIGSTK infobuff[8192];

    robots_parse(opt, robots, heap_adr(opt, ptr), hts_blk_body(r),
                 HTS_BUF(infobuff), robots_keep_root(opt), HTS_BUF(sitemaps));
    if (strnotempty(infobuff)) {
      hts_log_print(opt, LOG_INFO,
                    "Note: robots.txt forbidden links for %s are: %s",
                    adr_nologin(opt, heap_adr(opt, ptr)), infobuff);
      hts_log_print(opt, LOG_NOTICE,
                    "Note: due to %s remote robots.txt rules, links "
                    "beginning with these path will be forbidden: %s "
                    "(see in the options to disable this)",
                    adr_nologin(opt, heap_adr(opt, ptr)), infobuff);
    }
  }
  if (HTTP_IS_OK(r->statuscode))
    robots_mark_loaded(opt, robots, heap_adr(opt, ptr));
  /* robots_parse ran, so this body's rules gate the sitemap fetch.
     A failed probe still falls back to the well-known location. */
  hts_sitemap_robots(opt, heap_adr(opt, ptr), sitemaps);
}

/* Does a robots.txt with this status set no rules? Yes for 4xx (RFC 9309). */
static hts_boolean robots_status_sets_none(int code) {
  return code >= 400 && code < 500;
}

/* A 4xx robots.txt sets no rules, so the host's rules are known. */
static void mirror_robots_answered(httrackp *opt, int ptr,
                                   robots_wizard *robots, const htsblk *r) {
  if (ptr < opt->lien_tot && heap_at(opt, ptr) != NULL &&
      strnotempty(heap_sav(opt, ptr)) == 0 &&
      strcmp(heap_fil(opt, ptr), "/robots.txt") == 0 &&
      robots_status_sets_none(r->statuscode))
    robots_mark_loaded(opt, robots, heap_adr(opt, ptr));
}

/* Write a readme beside an HTML page stored without being scanned. */
static void write_unscanned_readme(httrackp *opt, int ptr, const htsblk *r) {
  char BIGSTK tempo[HTS_URLMAXSIZE * 2];
  FILE *fp;

  tempo[0] = '\0';
  strcpybuff(tempo, heap_sav(opt, ptr));
  strcatbuff(tempo, ".readme");

  /* filecreate() makes the directory, as the page is not saved yet */
  if ((fp = filecreate(NULL, tempo)) != NULL) {
    fprintf(fp,
            "Info-file generated by HTTrack Website Copier " HTTRACK_VERSION
            "%s" CRLF "" CRLF,
            hts_get_version_info(opt));
    fprintf(fp, "The file %s has not been scanned by HTS" CRLF,
            heap_sav(opt, ptr));
    fprintf(fp, "Some links contained in it may be unreachable locally." CRLF);
    fprintf(fp, "If you want to get these files, you have to set an upper "
                "recurse level, ");
    fprintf(fp, "and to rescan the URL." CRLF);
    fclose(fp);
    hts_owned_note(opt, tempo, HTS_OWNED_THIS_RUN);
    usercommand(opt, 0, NULL,
                fconv(OPT_GET_BUFF(opt), OPT_GET_BUFF_SIZE(opt), tempo), "",
                "");
  }

  hts_log_print(opt, LOG_WARNING, "Warning: store %s without scan: %s",
                r->contenttype, heap_sav(opt, ptr));
}

/* Save r's body as s, as filesave() does. */
static hts_boolean reply_save(httrackp *opt, const htsblk *r, const char *s) {
  FILE *const fp = filecreate(&opt->state.strc, s);

  return fp != NULL &&
         hts_write_reply_and_close(opt, r, fp, hts_blk_body(r), s, HTS_FALSE);
}

/* Save a body that is not on disk yet. */
static void mirror_save_file(httrackp *opt, int ptr, htsblk *r,
                             hts_errpage store_errpage) {
  if ((is_hypertext_mime(opt, r->contenttype, heap_fil(opt, ptr))) &&
      (!store_errpage) && (r->size > 0)) { // HTML
    write_unscanned_readme(opt, ptr, r);
  } else {
    // the moved page is HTML, so -p decides as for any page
    const int mode = store_errpage == HTS_ERRPAGE_MOVED ? HTS_GETMODE_HTML
                                                        : HTS_GETMODE_NONHTML;

    if ((opt->getmode & mode) != 0) {
      hts_log_print(opt, LOG_DEBUG, "Store %s: %s", r->contenttype,
                    heap_sav(opt, ptr));
    } else { // not allowed, such as a cgi-bin answering HTML
      hts_log_print(opt, LOG_DEBUG,
                    "non-html file ignored after upload at %s : %s",
                    adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
      if (r->adr) {
        freet(r->adr);
        r->adr = NULL;
      }
    }
  }

  // A failed transfer has no body: r->adr holds debris from the aborted
  // read, which would destroy the copy being re-fetched (#748).
  if (statuscode_is_http(r->statuscode) && (r->adr != NULL || r->size == 0)) {
    file_notify(opt, heap_adr(opt, ptr), heap_fil(opt, ptr), heap_sav(opt, ptr),
                1, 1, r->notmodified);
    if (r->size < 0 || !reply_save(opt, r, heap_sav(opt, ptr))) {
      int fcheck;

      hts_owned_withdraw(opt, heap_sav(opt, ptr));
      if ((fcheck = check_fatal_io_errno())) {
        hts_io_fatal_abort(opt);
      }
      hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "Unable to save file %s",
                    heap_sav(opt, ptr));
    } else if (strnotempty(r->lastmodified)) {
      hts_stamp_filetime(opt, heap_sav(opt, ptr), r->lastmodified);
    }
  }
}

/* Hand a saved file to the external parsers, such as the Java class one. */
static void mirror_parse_externals(httrackp *opt, int ptr,
                                   const htsmoduleStruct *str_base,
                                   int numero_passe, htsblk *r) {
  if (opt->parsejava && (opt->parsejava & HTSPARSE_NO_CLASS) == 0 &&
      hts_owned_existing(opt, heap_sav(opt, ptr))) {
    char BIGSTK buff_err_msg[1024];
    htsmoduleStruct BIGSTK str;

    mirror_module_str(&str, str_base, buff_err_msg, numero_passe, r);

    /* Parse if recognized */
    switch (hts_parse_externals(&str)) {
    case 1:
      hts_log_print(opt, LOG_DEBUG, "(External module): parsed successfully %s",
                    heap_sav(opt, ptr));
      break;
    case 0:
      hts_log_print(opt, LOG_DEBUG,
                    "(External module): couldn't parse successfully %s : %s",
                    heap_sav(opt, ptr), str.err_msg);
      break;
    }
  }
}

/* Move past the link at ptr, honouring the HTML-first passes, a quota and
   a stop request. Returns the next link, or lien_tot to end the loop. */
static int mirror_next_link(httrackp *opt, int ptr, int *numero_passe) {
  ptr++;

  // with -p7, HTML first, then the other files in a second pass
  if (opt->getmode & HTS_GETMODE_HTML_FIRST) {
    if (!*numero_passe) {
      while ((ptr < opt->lien_tot) ? (heap_at(opt, ptr)->pass2) : 0)
        ptr++;
    } else {
      while ((ptr < opt->lien_tot) ? (!heap_at(opt, ptr)->pass2) : 0)
        ptr++;
    }
    if (ptr >= opt->lien_tot) { // end of this pass
      if (!*numero_passe) {     // first pass
        hts_log_print(opt, LOG_DEBUG, "Now getting non-html files...");
        *numero_passe = 1; // second pass
        ptr = 0;
        while ((ptr < opt->lien_tot) ? (!heap_at(opt, ptr)->pass2) : 0)
          ptr++;
      }
    }
  }
  // over the quota?
  if (!back_checkmirror(opt)) {
    ptr = opt->lien_tot;
  } else {
    const int exit_xh = hts_load_acquire_int(&opt->state.exit_xh);

    if (exit_xh != 0) {
      hts_log_print(opt, LOG_ERROR,
                    exit_xh == 1 ? "Exit requested by shell or user"
                                 : "Exit requested by engine");
      ptr = opt->lien_tot;
    }
  }
  return ptr;
}

/* Tell --changes each file the previous index `old` (old.lst) lists. */
static void mirror_changes_listed(httrackp *opt, hts_span old) {
  const size_t root = StringLength(opt->path_html);
  char BIGSTK line[HTS_URLMAXSIZE * 2 + 2];
  char BIGSTK file[HTS_URLMAXSIZE * 2];
  size_t pos;

  if (!opt->changes)
    return;
  for (pos = 0; pos < old.len;) {
    if (old_lst_entry(opt, old, &pos, HTS_BUF(line), HTS_BUF(file)))
      hts_changes_previous(opt, file + root);
  }
}

/* -p0, -p1 and -p2 do not list the files they skip in new.lst. */
static hts_boolean saves_all_types(const httrackp *opt) {
  return (opt->getmode & HTS_GETMODE_HTML) != 0 &&
         (opt->getmode & HTS_GETMODE_NONHTML) != 0;
}

hts_boolean hts_purge_deletes(const httrackp *opt) {
  /* A page that gave up before parsing, or a banned host, keeps links out of
     new.lst, so their absence says nothing about the site. */
  return opt->delete_old && !opt->links_unqueued && saves_all_types(opt);
}

/* Would the engine refuse to save a page as rel, a path under path_html? */
static hts_boolean engine_reserved_path(const char *rel) {
  char BIGSTK esc[HTS_URLMAXSIZE * 2 + 2];

  strcpybuff(esc, rel);
  url_savename_escape_reserved(HTS_BUF(esc));
  return strcmp(esc, rel) != 0 ? HTS_TRUE : HTS_FALSE;
}

/* new.lst's lines, sorted twice so each purge lookup is a binary search. */
typedef struct listed_index {
  const char **exact;  /* by strcmp() */
  const char **folded; /* by hts_strcasecmp() */
  size_t count;
} listed_index;

static int listed_cmp(const void *a, const void *b) {
  return strcmp(*(const char *const *) a, *(const char *const *) b);
}

static int listed_cmp_ci(const void *a, const void *b) {
  return hts_strcasecmp(*(const char *const *) a, *(const char *const *) b);
}

/* Split lst, NUL-terminated, into its lines in place and index them.
   HTS_FALSE when out of memory. */
static hts_boolean listed_index_build(listed_index *ix, char *lst) {
  size_t n = 0, i = 0;
  char *p;

  memset(ix, 0, sizeof(*ix));
  for (p = lst; *p != '\0'; p++)
    if (*p == '\n')
      n++;
  n++;
  ix->exact = calloct(n, sizeof(*ix->exact));
  ix->folded = calloct(n, sizeof(*ix->folded));
  if (ix->exact == NULL || ix->folded == NULL) {
    freet(ix->exact);
    freet(ix->folded);
    return HTS_FALSE;
  }
  for (p = lst; *p != '\0';) {
    char *const eol = strchr(p, '\n');
    char *const next = eol != NULL ? eol + 1 : p + strlen(p);
    char *end = eol != NULL ? eol : next;

    if (end > p && end[-1] == '\r')
      end--;
    *end = '\0';
    if (*p != '\0')
      ix->exact[i++] = p;
    p = next;
  }
  ix->count = i;
  memcpy(ix->folded, ix->exact, i * sizeof(*ix->exact));
  qsort(ix->exact, i, sizeof(*ix->exact), listed_cmp);
  qsort(ix->folded, i, sizeof(*ix->folded), listed_cmp_ci);
  return HTS_TRUE;
}

static void listed_index_free(listed_index *ix) {
  freet(ix->exact);
  freet(ix->folded);
}

/* First index in sorted lines[0..n) not below key. */
static size_t listed_lower(const char *const *lines, size_t n, const char *key,
                           int (*cmp)(const char *, const char *)) {
  size_t lo = 0, hi = n;

  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;

    if (cmp(lines[mid], key) < 0)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo;
}

/* Does a line of the index start with prefix? */
static hts_boolean listed_has_prefix(const listed_index *ix,
                                     const char *prefix) {
  const size_t i = listed_lower(ix->exact, ix->count, prefix, strcmp);

  return i < ix->count && strncmp(ix->exact[i], prefix, strlen(prefix)) == 0;
}

static hts_boolean listed_has(const listed_index *ix, const char *line) {
  const size_t i = listed_lower(ix->exact, ix->count, line, strcmp);

  return i < ix->count && strcmp(ix->exact[i], line) == 0;
}

/* Is file, listed in old.lst only, the very file that new.lst lists under a
   name in another case? On a volume that ignores case they are one file. */
static hts_boolean listed_in_other_case(httrackp *opt, const listed_index *ix,
                                        const char *line, const char *file) {
  const size_t root = StringLength(opt->path_html);
  size_t i;

  for (i = listed_lower(ix->folded, ix->count, line, hts_strcasecmp);
       i < ix->count && hts_strcasecmp(ix->folded[i], line) == 0; i++) {
    const char *const other = ix->folded[i];
    const size_t len = strlen(other);
    char BIGSTK path[HTS_URLMAXSIZE * 2];

    if (len < 2 || root >= sizeof(path) || len - 2 >= sizeof(path) - root)
      continue;
    memcpy(path, StringBuff(opt->path_html), root);
    memcpy(path + root, other + 1, len - 2);
    path[root + len - 2] = '\0';
    if (fexist_utf8(path) && hts_same_file(file, path))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* --changes and --purge-old: compare old.lst with new.lst, report the files
   this run dropped, and with --purge-old delete them. */
static void mirror_purge_old(httrackp *opt) {
  char *old_lst, *new_lst;
  LLint old_sz = 0;
  const hts_boolean purge_files = hts_purge_deletes(opt);
  listed_index listed;

  hts_changes_indexed(opt);
  hts_changes_index_refusals(opt);
  //
  opt->state._hts_in_html_parsing = 3;
  //
  old_lst = readfile2_utf8(hts_logpath(opt, "hts-cache/old.lst"), &old_sz);
  if (old_lst != NULL) {
    mirror_changes_listed(opt, hts_span_at(old_lst, (size_t) old_sz));
    if (opt->delete_old && opt->links_unqueued) {
      hts_log_print(opt, LOG_WARNING,
                    "A page could not be fetched or parsed, or -H gave up on a "
                    "host, so some links were never scanned: keeping all "
                    "previously mirrored files");
    } else if (opt->delete_old && !saves_all_types(opt)) {
      hts_log_print(opt, LOG_WARNING,
                    "-p%d does not save every file type: keeping all "
                    "previously mirrored files",
                    opt->getmode);
    }
    new_lst = readfile2_utf8(hts_logpath(opt, "hts-cache/new.lst"), NULL);
    if (new_lst != NULL && !listed_index_build(&listed, new_lst)) {
      hts_log_print(opt, LOG_ERROR, "Not enough memory to purge old files");
      freet(new_lst);
    }
    if (new_lst != NULL) {
      const size_t root = StringLength(opt->path_html);
      const hts_span old = hts_span_at(old_lst, (size_t) old_sz);
      /* This holds filenote()'s longest line, "[" + savelst + "]". */
      char BIGSTK line[HTS_URLMAXSIZE * 2 + 2];
      char BIGSTK file[HTS_URLMAXSIZE * 2];
      size_t pos;
      int purge = 0;

      for (pos = 0; pos < (size_t) old_sz;) {
        if (!old_lst_entry(opt, old, &pos, HTS_BUF(line), HTS_BUF(file)))
          continue;
        /* an older mirror's page there is now a login bundle or the cache */
        if (engine_reserved_path(file + root))
          continue;
        if (!listed_has(&listed, line)) { // not found in the new list?
          if (fexist_utf8(file) &&        // still on disk
              !listed_in_other_case(opt, &listed, line, file)) {
            /* A transfer killed mid-flight also drops out of new.lst.
               Unless purged, its previous copy stands. */
            const hts_boolean kept =
                !purge_files && hts_savename_claimed(opt, file);

            hts_changes_dropped(opt, file + root, kept);
            if (purge_files) {
              hts_log_print(opt, LOG_INFO, "Purging %s", file);
              UNLINK(file);
              purge = 1;
            }
          }
        }
      }
      if (purge_files) { // emptied directories go with the files
        for (pos = 0; pos < (size_t) old_sz;) {
          size_t dir;

          if (!old_lst_entry(opt, old, &pos, HTS_BUF(line), HTS_BUF(file)))
            continue;
          dir = strlen(file);
          if (!chop_to_parent(file, root, &dir))
            continue;
          /* with the separator, a file named like the directory is not in it */
          line[dir - root + 2] = '\0';
          if (listed_has_prefix(&listed, line)) // a file under it is listed
            continue;
          while (RMDIR(file) == 0) { // it existed and was empty
            purge = 1;
            hts_log_print(opt, LOG_INFO, "Purging directory %s/", file);
            if (!chop_to_parent(file, root, &dir))
              break;
          }
        }
      }
      //
      if (purge_files && !purge) {
        hts_log_print(opt, LOG_INFO, "No files purged");
      }
      listed_index_free(&listed);
      freet(new_lst);
    }
    freet(old_lst);
  }
  //
  opt->state._hts_in_html_parsing = 0;
}

/* --changes after a stop: read the previous index, so the report tells new
   from changed, but report nothing gone, because the run did not finish. */
static void mirror_changes_previous(httrackp *opt) {
  LLint old_sz = 0;
  char *old_lst;

  hts_changes_indexed(opt);
  old_lst = readfile2_utf8(hts_logpath(opt, "hts-cache/old.lst"), &old_sz);
  if (old_lst != NULL)
    mirror_changes_listed(opt, hts_span_at(old_lst, (size_t) old_sz));
  freet(old_lst);
}

/* Write hts-run.json as running. */
static void mirror_run_begin(httrackp *opt) {
  hts_run_record rec;

  memset(&rec, 0, sizeof(rec));
  rec.outcome = HTS_RUN_RUNNING;
  rec.start = (time_t) HTS_STAT.stat_timestart;
  /* the final hts_run_write() reports a lost record */
  (void) !hts_run_write(opt, &rec);
}

/* Close --events, then write hts-run.json last, so a finished record means the
   other files are final. */
static void mirror_run_end(httrackp *opt, hts_boolean begun,
                           const hts_run_end *known) {
  hts_run_end e = *known;
  hts_run_record rec;

  memset(&rec, 0, sizeof(rec));
  /* a worker fault sets exit_xh only once the crawl thread checks for it */
  e.aborted = e.aborted || hts_worker_faulted() ||
              hts_load_acquire_int(&opt->state.exit_xh) == -1;
  e.max_links = opt->maxlinks_reached;
  e.warc_lost = e.warc_lost || warc_lost_opt(opt);
  e.cap_reached = back_stop_cap(opt);
  rec.refused = hts_events_refusals(opt);
  if (!hts_events_finish(opt) && e.lost == HTS_RUN_REASON_NONE)
    e.lost = HTS_RUN_REASON_EVENTS_WRITE;
  rec.outcome = hts_run_classify(&e, &rec.reason);
  opt->run_outcome = rec.outcome;
  opt->run_reason = rec.reason;
  if (!begun)
    return;
  rec.start = (time_t) HTS_STAT.stat_timestart;
  rec.end = time(NULL);
  rec.files = HTS_STAT.stat_files;
  rec.file_bytes = HTS_STAT.stat_bytes;
  /* as the log's summary line counts them */
  rec.updated = opt->is_update ? HTS_STAT.stat_updated_files : -1;
  rec.errors = fspc_get(opt, "error");
  rec.bytes_received = hts_stat_recv_get();
  rec.needs_server = hts_engine_of(opt)->needs_server;
  /* an engine error outranks the lost record */
  if (!hts_run_write(opt, &rec) && rec.outcome != HTS_RUN_ERROR) {
    opt->run_outcome = HTS_RUN_ERROR;
    opt->run_reason = HTS_RUN_REASON_RUN_WRITE;
  }
}

/* Write the end-of-mirror summary to the log, and close the ZIP cache with
   it. */
static void mirror_log_summary(httrackp *opt, hts_boolean aborted,
                               cache_back *cache) {
  char BIGSTK finalInfo[8192];
  char BIGSTK line[4096];
  char htstime[256];
  char ipfamily[64];
  const LLint recv = hts_stat_recv_get();
  const TStamp elapsed = time_local() - HTS_STAT.stat_timestart;
  const int requests_x10 = !opt->nokeepalive && HTS_STAT.stat_sockid > 0
                               ? (int) ((int64_t) HTS_STAT.stat_nrequests * 10 /
                                        HTS_STAT.stat_sockid)
                               : 0;

  sec2str(HTS_BUF(htstime), elapsed);
  hts_ipfamily_summary(HTS_BUF(ipfamily), opt->conn_ipv4, opt->conn_ipv6,
                       IPV6_resolver == 1);
  const hts_final_status st = {
      .aborted = aborted,
      .duration = htstime,
      .errors = fspc_get(opt, "error"),
      .warnings = fspc_get(opt, "warning"),
      .messages = fspc_get(opt, "info"),
      .transport_failures = opt->transport_failures,
      .links = (int) opt->lien_tot - 1,
      .files = (int) HTS_STAT.stat_files,
      .updated = opt->is_update ? (int) HTS_STAT.stat_updated_files : -1,
      .written = HTS_STAT.stat_bytes,
      .received = recv,
      .rate = recv / hts_max_i64(1, elapsed),
      .packed_files = HTS_STAT.total_packedfiles,
      .packed_bytes = HTS_STAT.total_packed,
      .unpacked_bytes = HTS_STAT.total_unpacked,
      .requests_x10 = requests_x10,
      .ipfamily = ipfamily,
      /* a fallback is news only to someone who asked for --mptcp */
      .show_mptcp = opt->mptcp_connections > 0 ||
                    (opt->mptcp == HTS_TRUE && opt->mptcp_fallbacks > 0),
      .mptcp_ok = opt->mptcp_connections,
      .mptcp_fallbacks = opt->mptcp_fallbacks,
      .sandbox = hts_sandbox_confined_by(),
  };

  hts_final_status_line(HTS_BUF(line), &st);
  slprintfbuff_clip(finalInfo, sizeof(finalInfo),
                    "HTTrack Website Copier/" HTTRACK_VERSION " %s" LF, line);

  // Log
  fprintf(opt->log, LF "%s", finalInfo);
  /* Test hook: lets a test bound jar walks by the requests sent */
  if (getenv("HTTRACK_DEBUG_COOKIE_WALKS") != NULL)
    fprintf(stderr, "cookie jar walks: %d" LF, hts_cookie_jar_walks());
  /* on disk now: the teardown in httpmirror() holds the only other flush,
     and a ^C or a kill arriving in it would drop this verdict. */
  fflush(opt->log);

  if (!cache_zip_close(opt, cache, finalInfo))
    cache->cacheLost = HTS_TRUE;
}

/* Clear the state that belongs to one mirror, not to the opt: an embedder
   reusing one opt would otherwise carry the last run's verdict and never purge
   again. */
static void mirror_run_reset(httrackp *opt) {
  opt->links_unqueued = HTS_FALSE;
  opt->abort_left_partial = HTS_FALSE;
  url_savename_refnames_start(opt);
  opt->abort_lock_polled_at = 0;
  opt->pause_lock_polled_at = 0;
  opt->transport_failures = 0;
  opt->mptcp_connections = 0;
  opt->mptcp_fallbacks = 0;
  opt->conn_ipv4 = 0;
  opt->conn_ipv6 = 0;
  opt->upper_links_refused = HTS_FALSE;
  memset(&hts_engine_of(opt)->needs_server, 0,
         sizeof(hts_engine_of(opt)->needs_server));
  opt->maxlinks_reached = HTS_FALSE;
  opt->run_outcome = HTS_RUN_RUNNING;
  opt->run_reason = HTS_RUN_REASON_NONE;
  /* left over from a previous run */
  hts_addurl_free(hts_addfilter_take(opt));
  hts_addurl_free(hts_setfilters_take(opt));
}

/* Zero the transfer statistics and start the mirror clocks. */
static void mirror_stats_start(const httrackp *opt, TStamp *last_info_shell,
                               TStamp *makestat_time) {
  memset(&HTS_STAT, 0, sizeof(HTS_STAT));
  hts_mirror_clock_start();
  HTS_STAT.istat_timestart[0] = HTS_STAT.istat_timestart[1] = mtime_monotonic();
  hts_stat_recv_set(0);
  HTS_STAT.istat_bytes[0] = HTS_STAT.istat_bytes[1] = 0;
  mirror_stat_timers_start(opt, last_info_shell, makestat_time);
}

/* Attach the cookie jar and load cookies.txt. Returns 0 when cookies are off,
   COOKIE_LOAD_KEEP when --cookies-file is loaded later, else cookie_load's. */
static int mirror_cookies_start(httrackp *opt, t_cookie *cookie) {
  int refused;

  if (!opt->accept_cookie) {
    opt->cookie = NULL;
    if (strnotempty(StringBuff(opt->cookies_file)))
      hts_log_print(opt, LOG_WARNING,
                    "Cookies are disabled, so the cookies file %s is not read",
                    StringBuff(opt->cookies_file));
    return 0;
  }
  opt->cookie = cookie;
  cookie->max_len = COOKIE_MAX_JAR;
  strcpybuff(cookie->data, "");
  // loaded once the start URLs are known, and left alone until then
  if (strnotempty(StringBuff(opt->cookies_file)))
    return COOKIE_LOAD_KEEP;
  refused =
      cookie_load(opt, opt->cookie, StringBuff(opt->path_log), "cookies.txt");
  cookie_load(opt, opt->cookie, "", "cookies.txt");
  return refused;
}

/* Read an index template from path_bin, or fall back to the built-in one. */
static char *mirror_template_load(const httrackp *opt, const char *name,
                                  const char *fallback) {
  char path[CATBUFF_SIZE];
  /* an overlong path_bin reads name as if no data directory were found */
  const hts_boolean joined =
      hts_fpath_join(HTS_BUF(path), StringBuff(opt->path_bin), name);

  return readfile_or(joined ? path : name, fallback);
}

/* Clear the cache block and create its hash tables. On HTS_FALSE the caller
   still owns, and frees, any table already created. */
static hts_boolean mirror_cache_tables_new(httrackp *opt, cache_back *cache,
                                           coucal *hashtable, coucal *tests,
                                           coucal *kept) {
  memset(cache, 0, sizeof(cache_back));
  cache->type = opt->cache;
  cache->errlog = cache->log = opt->log;
  cache->ptr_ant = cache->ptr_last = 0;

  *hashtable = coucal_new(0);
  *tests = coucal_new(0);
  *kept = coucal_new(0);
  if (*hashtable == NULL || *tests == NULL || *kept == NULL)
    return HTS_FALSE;
  hts_set_hash_handler(*hashtable, opt);
  hts_set_hash_handler(*tests, opt);
  hts_set_hash_handler(*kept, opt);
  coucal_set_name(*hashtable, "cache_hashtable");
  coucal_set_name(*tests, "cache_tests");
  coucal_set_name(*kept, "cache_kept");
  coucal_value_is_malloc(*tests, 1);
  cache->hashtable = (void *) *hashtable;
  cache->cached_tests = (void *) *tests;
  cache->kept = *kept;
  return HTS_TRUE;
}

/* Size the seed page for url1 and the -%L list, or (size_t) -1 on overflow. */
static size_t seed_page_size(const httrackp *opt, const char *url1) {
  const size_t url_len = strlen(url1);
  const LLint list_sz =
      StringNotEmpty(opt->filelist) ? fsize_utf8(StringBuff(opt->filelist)) : 0;
  /* A one-byte token becomes "http://a\n", so reserve five bytes per input
     byte. -1 refuses a size that would overflow. */
  const LLint list_room =
      list_sz > 0 ? (list_sz <= INT64_MAX / 5 ? list_sz * 5 : -1) : 0;
  const size_t url_room =
      url_len <= (((size_t) -2) - 8192) / 5 ? 8192 + url_len * 5 : (size_t) -1;

  return url_room != (size_t) -1 ? llint_grow_size_t(url_room, list_room, 0)
                                 : (size_t) -1;
}

/* Run the loop callback, then open the previous mirror's cache even if the
   callback asked to stop. */
static void mirror_cache_open_previous(httrackp *opt, cache_back *cache) {
  opt->state._hts_in_html_parsing = 4;
  if (!RUN_CALLBACK7(opt, loop, NULL, 0, 0, 0, opt->lien_tot, 0, NULL)) {
    hts_note_stop(&opt->state.exit_xh);
  }
  cache_init(cache, opt);
  back_claims_snapshot(opt, cache);
  hts_changes_previous_cache(opt, cache);
  opt->state._hts_in_html_parsing = 0;
}

/* Raise maxsoc to at least 1, allocate the backing slots and sweep a killed
   run's spool. Returns NULL after logging why when memory runs out. */
static struct_back *mirror_back_setup(httrackp *opt) {
  /* at least one socket, or nothing is ever fetched */
  if (opt->maxsoc <= 0)
    opt->maxsoc = 1;
  /* How many HTML files may sit in memory at once. Sized generously: HTML
     takes little room and everything else is written straight to disk. */
  const int back_max = back_max_slots(opt->maxsoc);
  struct_back *const sback = back_new(opt, back_max);

  if (sback == NULL) {
    hts_log_print(opt, LOG_PANIC,
                  "Not enough memory, can not allocate %d backing slots",
                  back_max);
    return NULL;
  }
  /* a killed run cannot clean up its own spool */
  back_spool_sweep(opt);
  return sback;
}

/* Create a -#Z or -#T report in the log directory, headed by title. */
static FILE *mirror_report_open(httrackp *opt, const char *name,
                                const char *title) {
  const char *const path = hts_logpath(opt, name);
  /* the tracking report lists URLs with their logins */
  FILE *const fp = hts_fopen_private(path, "wb");

  if (fp != NULL) {
    fprintf(fp, "%s, every minutes" LF LF, title);
    fflush(fp);
  }
  return fp;
}

int httpmirror(char *url1, httrackp *opt, hts_boolean *completed_out) {
  char *primary = NULL;         // première page, contenant les liens à scanner
  hash_struct hash;             // système de hachage, accélère la recherche dans les liens
  hash_struct *const hashptr = &hash;
  t_cookie BIGSTK cookie;       // gestion des cookies
  int cookies_file_refused = 0; // cookie_load result for the jar to rewrite

  int ptr;                      // pointeur actuel sur les liens
  int retcode = 1; // return code for the single exit; a bailout sets -1
  hts_boolean rollback = HTS_FALSE;  // set to roll back the cache at cleanup
  hts_boolean completed = HTS_FALSE; // set once the crawl loop reaches its end
  hts_boolean aborted = HTS_FALSE; // set when it stops with links left instead
  hts_boolean changes_partial = HTS_FALSE;   // --changes reports a stopped run
  hts_run_reason lost = HTS_RUN_REASON_NONE; // an output that failed
  hts_boolean stopped = HTS_FALSE;   // a stop or an exit request ended the loop
  hts_boolean run_begun = HTS_FALSE; // hts-run.json says running
  hts_boolean listed;                // hts-cache/new.lst was open
  hts_boolean rollback_warc_lost = HTS_FALSE; // the rollback dropped a loss
  int seed_failure = HTS_RUN_REASON_NONE;     // the first start URL's failure
  int unsaved;                                // pages never saved, uncounted

  //
  int numero_passe = 0;         // deux passes pour html puis images
  struct_back *sback = NULL;
  htsblk BIGSTK r;              // retour de certaines fonctions
  hts_slot_strings req_strings = {STRING_EMPTY, STRING_EMPTY, STRING_EMPTY};

  // pour les stats, nombre de fichiers & octets écrits
  LLint stat_fragment = 0;      // pour la fragmentation

  TStamp last_info_shell = 0;
  int info_shell = 0;

  // filtres
  char **filters = NULL;

  int filptr = 0;

  //
  int makeindex_done = 0;       // lorsque l'index sera fait
  FILE *makeindex_fp = NULL;
  int makeindex_links = 0;
  char BIGSTK makeindex_firstlink[HTS_URLMAXSIZE * 2];

  // statistiques (mode #Z)
  FILE *makestat_fp = NULL;     // fichier de stats taux transfert
  FILE *maketrack_fp = NULL;    // idem pour le tracking
  TStamp makestat_time = 0;     // attente (secondes)
  LLint makestat_total = 0;     // repère du nombre d'octets transférés depuis denrière stat
  int makestat_lnk = 0;         // idem, pour le nombre de liens

  //
  char BIGSTK codebase[HTS_URLMAXSIZE * 2];     // base pour applet java
  char BIGSTK base[HTS_URLMAXSIZE * 2]; // base pour les autres fichiers

  //
  cache_back BIGSTK cache;
  robots_wizard BIGSTK robots;  // gestion robots.txt
  coucal cache_hashtable = NULL;
  coucal cache_tests = NULL;
  coucal cache_kept = NULL;

  //
  char *template_header = NULL, *template_body = NULL, *template_footer = NULL;

  //
  codebase[0] = '\0';
  base[0] = '\0';
  //
  cookie.auth.next = NULL;
  cookie.auth.auth[0] = cookie.auth.prefix[0] = '\0';
  /* Before the first XH_extuninit, whose checkrobots_free() frees these. */
  memset(&robots, 0, sizeof(robots)); // the list head holds no rules
  opt->robotsptr = &robots;
  /* The first XH_extuninit may run before hash_init(), and frees it. */
  memset(&hash, 0, sizeof(hash));
  //

  mirror_run_reset(opt);

  /* before the first bailout below, each of which leaves it false */
  set_mirror_completed(opt, completed_out, HTS_FALSE);

  mirror_stats_start(opt, &last_info_shell, &makestat_time);
  // init external modules
  htspe_init();

  cookies_file_refused = mirror_cookies_start(opt, &cookie);

  hts_store_release_int(&opt->state.exit_xh, 0);
  /* a fault a previous mirror recovered from must not abort this one */
  hts_worker_fault_clear();

  // initialiser usercommand
  usercommand(opt, opt->sys_com_exec, StringBuff(opt->sys_com), "", "", "");

  // initialiser verif_backblue
  verif_backblue(opt, NULL);
  opt->state.verif_external_status = 0;

  template_header = mirror_template_load(opt, "templates/index-header.html",
                                         HTS_INDEX_HEADER);
  template_body =
      mirror_template_load(opt, "templates/index-body.html", HTS_INDEX_BODY);
  template_footer = mirror_template_load(opt, "templates/index-footer.html",
                                         HTS_INDEX_FOOTER);

  if (opt->kindex != HTS_KINDEX_OFF)
    index_init(StringBuff(opt->path_html));

  if (!mirror_cache_tables_new(opt, &cache, &cache_hashtable, &cache_tests,
                               &cache_kept)) {
    printf("PANIC! : Not enough memory [%d]\n", __LINE__);
    XH_extuninit;
    return 0;
  }

  opt->maxfilter = hts_max_int(opt->maxfilter, 128);
  if (filters_init(&filters, opt->maxfilter, 0) == 0) {
    printf("PANIC! : Not enough memory [%d]\n", __LINE__);
    XH_extuninit;
    return 0;
  }
  filters_bind(opt, &filters, &filptr);

  // hash table
  opt->hash = &hash;

  // a change report left by a previous crawl on this opt is not this one's
  hts_changes_free_opt(opt);
  hts_manifest_start(opt);

  // initialize link heap
  if (!hts_record_init(opt)) {
    printf("PANIC! : Not enough memory [%d]\n", __LINE__);
    XH_extuninit;
    return 0;
  }

  // initialiser ptr et lien_tot
  ptr = 0;

  // initialiser hachage
  hash_init(opt, &hash, opt->urlhack);
  owned_begin(opt);
  // note: we need a cast because of the const
  hash.liens = (const lien_url *const*const*) &opt->liens;

  {
    const size_t primary_len = seed_page_size(opt, url1);

    // a seed page linking the start URLs, so they pass the same robot checks
    primary = primary_len != (size_t) -1 ? (char *) malloct(primary_len) : NULL;
    if (!primary) {
      printf("PANIC! : Not enough memory [%d]\n", __LINE__);
      XH_extuninit;
      return 0;
    }
    htsbuff primarybuff = htsbuff_ptr(primary, primary_len);

    if (!seed_parse_args(opt, url1, &primarybuff, &filptr)) {
      freet(primary);
      XH_extuninit;
      return 0;
    }
    opt->user_filters = filptr; /* everything so far came from the user */

    /* --why: print which filter rule decides for this URL, then stop */
    if (StringNotEmpty(opt->why_url)) {
      mirror_why(opt, filters, filptr);
      freet(primary);
      /* --why answered; no mirror was asked for. The store comes first
         because the teardown below fires the end callback. */
      set_mirror_completed(opt, completed_out, HTS_TRUE);
      XH_extuninit;
      return 1;
    }

    /* load URL file list */
    /* OPTIMIZED for fast load */
    /* set when a -%L line named a login bundle that was refused */
    const hts_boolean bundle_refused = StringNotEmpty(opt->filelist) &&
                                       !seed_append_filelist(opt, &primarybuff);

    // the --cookies-file is the whole jar, because the crawl writes it back
    if (opt->accept_cookie && strnotempty(StringBuff(opt->cookies_file))) {
      char BIGSTK start_url[HTS_URLMAXSIZE * 2];
      const size_t first = strcspn(primary, "\n");
      const char *const seed =
          hts_buf_put_span(HTS_BUF(start_url), hts_span_at(primary, first))
              ? start_url
              : "";

      cookies_file_refused = cookie_load_from(
          opt, opt->cookie, "", StringBuff(opt->cookies_file), seed);
    }

    // bundle url lines join the start URLs, and bundle cookies go to the jar
    if (bundle_refused || !bundle_start(opt, &primary, &primarybuff)) {
      /* the jar may hold half a bundle, so it is not saved */
      cookies_file_refused = COOKIE_LOAD_KEEP;
      freet(primary);
      XH_extuninit;
      return 0;
    }

    // lien primaire
    if (!hts_record_link(
            opt, "primary", "/primary",
            fslash(OPT_GET_HTS_BUF(opt),
                   hts_optpath(opt, StringBuff(opt->path_html_utf8),
                               "index.html")),
            "", "", NULL)) {
      freet(primary);
      XH_extuninit;             // désallocation mémoire & buffers
      return 0;
    }
    hts_link_set_self_parented(opt, opt->depth + 1, 0);

    /* --sitemap: queue the sitemap probe just after the seeds, so its URLs are
       injected before the crawl gets far. */
    hts_sitemap_free(opt); /* an earlier mirror may have left a doc list */
    if (opt->sitemap || StringNotEmpty(opt->sitemap_url))
      seed_sitemap(opt, primary);

    mirror_cache_open_previous(opt, &cache);
  }

  sback = mirror_back_setup(opt);
  if (sback == NULL) {
    freet(primary);
    XH_extuninit;
    return 0;
  }
  if (opt->makestat)
    makestat_fp =
        mirror_report_open(opt, "hts-stats.txt", "HTTrack statistics report");
  if (opt->maketrack)
    maketrack_fp =
        mirror_report_open(opt, "hts-track.txt", "HTTrack tracking report");
  // no start link, e.g. "httrack www.*" with wildcards only
  if (opt->lien_tot <= 0) {
    hts_log_print(opt, LOG_ERROR,
                  "You MUST specify at least one complete URL, and not only wildcards!");
  }

  /* Send options to callback functions */
  RUN_CALLBACK0(opt, chopt);

  if (opt->waittime > 0)
    mirror_wait_start_time(opt, sback, &last_info_shell, &makestat_time);
  /* Info for wrappers */
  hts_log_print(opt, LOG_INFO, "engine: start");
  if (!RUN_CALLBACK0(opt, start)) {
    freet(primary);
    XH_extuninit;
    return 1;
  }
  mirror_run_begin(opt);
  run_begun = HTS_TRUE;
  if (!hts_control_start(opt, primary)) {
    retcode = -1;
    goto cleanup;
  }
  // ------------------------------------------------------------

  const htsmoduleStruct str_base = {.addLink = htsAddLink,
                                    .opt = opt,
                                    .sback = sback,
                                    .cache = &cache,
                                    .hashptr = hashptr,
                                    .ptr_ = &ptr};
  const htsmoduleStructExtended stre_base = {
      .exit_xh_ = &opt->state.exit_xh,
      .base = base,
      .codebase = codebase,
      .filters_ = &filters,
      .filptr_ = &filptr,
      .robots_ = &robots,
      .hash_ = &hash,
      .makeindex_done_ = &makeindex_done,
      .makeindex_fp_ = &makeindex_fp,
      .makeindex_links_ = &makeindex_links,
      .makeindex_firstlink_ = makeindex_firstlink,
      .template_header_ = template_header,
      .template_body_ = template_body,
      .template_footer_ = template_footer,
      .stat_fragment_ = &stat_fragment,
      .makestat_time_ = &makestat_time,
      .makestat_fp = makestat_fp,
      .makestat_total_ = &makestat_total,
      .makestat_lnk_ = &makestat_lnk,
      .maketrack_fp = maketrack_fp,
      .seed_failure_ = &seed_failure};

  do {
    int error = 0; // skip the link when set
    hts_errpage store_errpage = HTS_ERRPAGE_NONE;
    hts_boolean cancelled = HTS_FALSE;
    hts_fetch_end end = {HTS_FALSE, HTS_RUN_REASON_NONE, HTS_FALSE};
    hts_boolean is_binary = HTS_FALSE;
    /* body read back from disk (implies is_write=1) */
    hts_boolean is_loaded_from_file = HTS_FALSE;
    char BIGSTK loc[HTS_LOCATION_SIZE]; // redirect target

    // Ici on charge le fichier (html, gif..) en mémoire
    // Les HTMLs sont traités (si leur priorité est suffisante)

    // effacer r
    mirror_request_init(opt, &r, loc, &req_strings);

    if (!error) {

      // Skip empty/invalid/done in background
      if (heap_at(opt, ptr)) {
        ptr = mirror_skip_ready(opt, ptr);
        // We're done!
        if (ptr == opt->lien_tot) {
          goto jump_if_done;
        }
      }
      if (heap_at(opt, ptr) != NULL) { // on a qq chose à récupérer?

        hts_log_print(opt, LOG_DEBUG, "Wait get: %s%s",
                      adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
        if (ptr == 0) {         // premier lien à parcourir: lien primaire construit avant
          r.adr = primary;
          primary = NULL;
          r.statuscode = HTTP_OK;
          r.size = strlen(r.adr);
          r.soc = INVALID_SOCKET;
          strcpybuff(r.contenttype, "text/html");
        } else {                // backing, multiples sockets
          /*
           **************************************
           Get the next link, waiting for other files, handling external callbacks
           */
          {
            char BIGSTK buff_err_msg[1024];
            htsmoduleStruct BIGSTK str;
            htsmoduleStructExtended BIGSTK stre;

            mirror_module_str(&str, &str_base, buff_err_msg, numero_passe, &r);
            mirror_module_stre(&stre, &stre_base, &r, &error, &store_errpage,
                               &cancelled, &end);
            /* FUNCTION DEPENDANT */
            stre.loc_ = loc;
            stre.last_info_shell_ = &last_info_shell;
            stre.info_shell_ = &info_shell;

            /* Parse */
            if (hts_mirror_wait_for_next_file(&str, &stre) ==
                HTS_NEXT_FILE_DONE)
              goto jump_if_done;
          }
        }

      } else { // lien vide..
        hts_log_print(opt, LOG_WARNING, "Warning, link #%d empty", ptr);
        error = 1;
        goto jump_if_done;
      } // test si url existe (non vide!)

      /* report a size refusal like any other, but robots.txt is no link */
      if (r.statuscode == STATUSCODE_TOO_BIG &&
          strcmp(heap_fil(opt, ptr), "/robots.txt") != 0) {
        const int from = heap_at(opt, ptr)->precedent;

        /* a self-parented seed has no referrer */
        hts_link_refused(opt, from != ptr ? from : 0, heap_adr(opt, ptr),
                         heap_fil(opt, ptr), HTS_REFUSAL_SIZE, NULL);
      }
      // check the size after the fact
      if (!error) {
        if (hts_body_missing_unexpectedly(&r)) {
          // maybe the file was too big?
          if (istoobig(opt, r.totalsize, opt->maxfile_html,
                       opt->maxfile_nonhtml, r.contenttype)) {
            error = 0;
            hts_log_print(
                opt, LOG_WARNING,
                "Big file cancelled according to user's preferences: %s%s",
                adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
          }
        }
      }

      // -------------------- 
      // BOGUS MIME TYPE HACK
      // Check if we have a bogus MIME type
      // example: 
      // Content-type="text/html"
      // and 
      // Content-disposition="foo.jpg"
      // --------------------
      if (!error) {
        is_binary = fix_bogus_mime(opt, ptr, &r);

        /* Load file and decode if necessary, before content-binary check. (3.43) */
        if (load_body_from_disk(opt, ptr, &r, store_errpage))
          is_loaded_from_file = HTS_TRUE;

        /* hashed before the edits below and the parser change the body */
        if (opt->manifest && r.adr != NULL)
          (void) !hts_sha256_hex_mem(hts_blk_body(&r),
                                     HTS_BUF(end.payload_sha256));
        is_binary =
            normalize_body_chars(opt, &cache, ptr, &r, is_binary, &error);
      }

      /*
       **************************************
       Check "Moved permanently" and other similar errors, retrying URLs if necessary and handling
       redirect pages.
       */
      if (!error) {
        char BIGSTK buff_err_msg[1024];
        htsmoduleStruct BIGSTK str;
        htsmoduleStructExtended BIGSTK stre;

        mirror_module_str(&str, &str_base, buff_err_msg, numero_passe, &r);
        mirror_module_stre(&stre, &stre_base, &r, &error, &store_errpage,
                           &cancelled, &end);

        /* Parse */
        {
          const int nlinks = opt->lien_tot;

          if (hts_mirror_check_moved(&str, &stre) != 0) {
            retcode = -1;
            goto cleanup;
          }
          /* A redirect re-queues the target as a fresh link; without carrying
             the marking over, a moved sitemap is fetched and then ignored. */
          if (opt->sitemap_state != NULL && opt->lien_tot > nlinks &&
              hts_sitemap_pending(opt, heap_adr(opt, ptr),
                                  heap_fil(opt, ptr))) {
            hts_sitemap_redirect(opt, heap_adr(opt, ptr), heap_fil(opt, ptr),
                                 heap_top(opt)->adr, heap_top(opt)->fil);
          }
        }
      }

    }                           // if !error

    if (!error) {

      /* Load file and decode if necessary, after redirect check. */
      if (load_body_from_disk(opt, ptr, &r, store_errpage))
        is_loaded_from_file = HTS_TRUE;

      if (opt->sitemap_state != NULL &&
          hts_sitemap_pending(opt, heap_adr(opt, ptr), heap_fil(opt, ptr)))
        mirror_sitemap_ingest(opt, ptr, &str_base, numero_passe, &r);

      type_untyped_body(opt, ptr, &r, is_binary);

      drop_foreign_asset_depth(opt, ptr, &r, is_binary);

      if (mirror_should_parse(opt, ptr, &r, is_binary, store_errpage)) {
        char page_charset[32];

        /* Remove file if being processed */
        if (is_loaded_from_file) {
          (void) UNLINK(fconv(OPT_GET_BUFF(opt), OPT_GET_BUFF_SIZE(opt),
                              heap_sav(opt, ptr)));
          is_loaded_from_file = HTS_FALSE;
        }

        /* Detect charset to convert links into proper UTF8 filenames */
        detect_page_charset(opt, ptr, &r, HTS_BUF(page_charset));

        /* Info for wrappers */
        hts_log_print(opt, LOG_INFO, "engine: check-html: %s%s",
                      adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
        {
          char BIGSTK buff_err_msg[1024];
          htsmoduleStruct BIGSTK str;
          htsmoduleStructExtended BIGSTK stre;

          mirror_module_str(&str, &str_base, buff_err_msg, numero_passe, &r);
          /* NULL when conversion is off, empty when the document declared no
             charset; the parser tells the two apart */
          str.page_charset_ = opt->convert_utf8 ? page_charset : NULL;
          mirror_module_stre(&stre, &stre_base, &r, &error, &store_errpage,
                             &cancelled, &end);

          /* Parse */
          if (htsparse(&str, &stre) != 0) {
            retcode = -1;
            goto cleanup;
          }
        }
      } else {                              // not parsed: save it as it is
        if (strnotempty(heap_sav(opt, ptr)) == 0) {           // no save path
          if (strcmp(heap_fil(opt, ptr), "/robots.txt") == 0) // robots.txt
            mirror_robots_txt(opt, ptr, &robots, &r);
        } else if (!r.is_write) {
          // Not on disk yet: save it, with a readme beside unscanned HTML.
          mirror_save_file(opt, ptr, &r, store_errpage);
        }

        /* External modules */
        mirror_parse_externals(opt, ptr, &str_base, numero_passe, &r);
      }

      /* Post-processing */
      if (hts_owned_existing(opt, heap_sav(opt, ptr))) {
        usercommand(opt, 0, NULL, heap_sav(opt, ptr), heap_adr(opt, ptr),
                    heap_fil(opt, ptr));
      }

    } // if !error
    hts_manifest_record(opt, ptr, &r, &end, cancelled);

  jump_if_done:
    mirror_robots_answered(opt, ptr, &robots, &r);
    // libérer les liens
    if (r.adr) {
      freet(r.adr);
      r.adr = NULL;
    }                           // libérer la mémoire!
    /* a robots.txt the main loop is done with counts as answered */
    if (ptr < opt->lien_tot && heap_at(opt, ptr) != NULL &&
        strcmp(heap_fil(opt, ptr), "/robots.txt") == 0) {
      robots_answered(&robots, heap_adr(opt, ptr));
      /* an add waiting for it goes in before the loop can end */
      if (hts_control_awaits_robots(opt)) {
        char BIGSTK buff_err_msg[1024];
        htsmoduleStruct BIGSTK str;
        htsmoduleStructExtended BIGSTK stre;

        mirror_module_str(&str, &str_base, buff_err_msg, numero_passe, &r);
        mirror_module_stre(&stre, &stre_base, &r, &error, &store_errpage,
                           &cancelled, &end);
        hts_mirror_apply_control(&str, &stre);
      }
    }

    ptr = mirror_next_link(opt, ptr, &numero_passe);
  } while(ptr < opt->lien_tot);

  /* A cap can end the loop just after a transfer finished, so finalize it. */
  back_clean(opt, &cache, sback);
  unsaved = back_finish_leftovers(opt, &cache, sback);

  /* Once more, for a worker that faulted after the loop's last check: the
     verdict below and the exit status both read exit_xh. */
  back_check_worker_fault(opt);

  /* A stop request cuts the mirror short whether or not the loop ran out of
     links: with one pending, the parser stops queueing the links it finds. */
  stopped = hts_load_acquire_int(&opt->state.stop) != 0 ||
            hts_load_acquire_int(&opt->state.exit_xh) == 1;
  aborted = stopped || hts_load_acquire_int(&opt->state.exit_xh) != 0;
  /* A cap, a stop or an engine abort such as -#L writes a partial change
     report, because the files this run wrote stay on disk. */
  changes_partial = aborted && opt->changes && !hts_worker_faulted();
  //
  //
  //

  /*
     Ensure the index is being closed
   */
  hts_finish_makeindex(opt, &makeindex_done, &makeindex_fp, makeindex_links,
                       makeindex_firstlink, template_footer, "", "");

  /* 
     updating-a-remotely-deteted-website hack
     no much data transferred, no data saved
     <no files successfulyl saved>
     we assume that something was bad (no connection)
     just backup old cache and restore everything
   */
  /* a page received but never saved still came in */
  if (HTS_STAT.stat_files + unsaved <= 0 &&
      hts_stat_recv_get() < 32768 /* should be fine */
  ) {
    /* not a notice: the session is rolled back and the WARC aborted */
    hts_log_print(opt, LOG_WARNING,
                  "No data seems to have been transferred during this session! "
                  ": restoring previous one!");
    /* this run replaces nothing, so its archive must not be committed */
    rollback_warc_lost = warc_abort_opt(opt);
    changes_partial = HTS_FALSE;
    /* 2 exits 0, so it must not overwrite an earlier abort, such as a crash on
       the first fetch. */
    if (hts_load_acquire_int(&opt->state.exit_xh) != -1) {
      /* interrupted (no connection detected) */
      hts_store_release_int(&opt->state.exit_xh, 2);
    }
    rollback = HTS_TRUE;
    goto cleanup;
  }
  listed = cache.lst != NULL;
  cache_lists_close(opt, &cache);
  // purger!
  if (listed && cache.indexLost) {
    /* new.lst lacks files this run saved, which the purge would delete */
    if (opt->delete_old || opt->changes)
      hts_log_print(opt, LOG_WARNING,
                    "hts-cache/new.lst is incomplete: keeping all previously "
                    "mirrored files");
  } else if (listed) {
    /* old.lst minus new.lst is the set of files the previous mirror had and
       this one does not. --changes reports it; only --purge-old acts on it.
       For a stopped mirror it is mostly what the run never got to. */
    if (aborted) {
      if (opt->delete_old || opt->changes) {
        hts_log_print(opt, LOG_WARNING,
                      "Mirror aborted: keeping all previously mirrored files");
      }
      if (changes_partial)
        mirror_changes_previous(opt);
    } else if (opt->delete_old || opt->changes) {
      mirror_purge_old(opt);
    }
  }
  // fin purge!
  if (changes_partial)
    hts_changes_partial(opt);

  /* --single-file: inline each page's assets now the tree is final, after the
     purge has deleted whatever this run dropped. */
  singlefile_process_mirror(opt);

  // Indexation
  if (opt->kindex != HTS_KINDEX_OFF)
    index_finish(StringBuff(opt->path_html), opt->kindex);

  if (opt->log != NULL) {
    mirror_log_summary(opt, aborted, &cache);
  } else if (!cache_zip_close(
                 opt, &cache,
                 "Created by HTTrack Website Copier/" HTTRACK_VERSION)) {
    /* closed here rather than in XH_uninit, so hts-run.json can report it */
    cache.cacheLost = HTS_TRUE;
  }

  // ending
  usercommand(opt, 0, NULL, NULL, NULL, NULL);
  completed = !aborted;

cleanup:
  /* single exit: every bailout jumps here, so the closes below always run */
  /* the summary above is skipped by every bailout, so the notes go here */
  if (opt->log != NULL) {
    char BIGSTK upperNote[256];
    char BIGSTK serverNote[256];

    if (hts_upper_links_note(opt, HTS_BUF(upperNote)))
      fprintf(opt->log, "(%s)" LF, upperNote);
    if (hts_needs_server_note(&hts_engine_of(opt)->needs_server,
                              HTS_BUF(serverNote)))
      fprintf(opt->log, "(%s)" LF, serverNote);
  }
  /* Set the verdict first, because XH_uninit below fires the end callback that
     reads it. Nothing below this label assigns `completed`. */
  set_mirror_completed(opt, completed_out, completed);
  warc_close_opt(opt); /* a no-op once warc_abort_opt() has run */
  /* a bailout, a worker fault or a rollback keeps the previous run's report */
  if (completed || changes_partial) {
    if (!hts_changes_close_opt(opt))
      lost = HTS_RUN_REASON_CHANGES_WRITE;
  } else {
    hts_changes_free_opt(opt);
  }
  if (!hts_manifest_close_opt(opt) && lost == HTS_RUN_REASON_NONE)
    lost = HTS_RUN_REASON_MANIFEST_WRITE;
  /* The purge step closed new.lst and new.txt, and the summary new.zip. */
  if (lost == HTS_RUN_REASON_NONE && cache.indexLost)
    lost = HTS_RUN_REASON_INDEX_WRITE;
  if (lost == HTS_RUN_REASON_NONE && cache.cacheLost)
    lost = HTS_RUN_REASON_CACHE_WRITE;
  /* A loop callback quitting mid-page is a stop. Any other bailout is an
     abort, because completed is still false. */
  const hts_boolean quit =
      retcode < 0 && hts_load_acquire_int(&opt->state.exit_xh) == 1;
  const hts_run_end run_end = {.warc_lost = rollback_warc_lost,
                               .stopped = stopped || quit,
                               .rollback = rollback,
                               .completed = completed,
                               .lost = lost,
                               .seed = (hts_run_reason) seed_failure};
  /* before the summary closes hts-events.jsonl */
  hts_control_drain(opt);
  hts_patterns_finish(opt);
  mirror_run_end(opt, run_begun, &run_end);
  /* after the run record, which --events gates, since it turns that back off */
  hts_control_end(opt);
  hts_sitemap_free(opt);
  url_savename_refnames_free(opt);
  hts_owned_end(opt);
  hts_security_caps_flush(opt); /* the log closes after we return */

  // désallocation mémoire & buffers
  freet(primary); /* NULL once the first link adopted it */
  XH_uninit;
  hts_slot_strings_free(&req_strings);
  /* reconcile renames the cache files XH_uninit just closed, so it runs last */
  if (rollback)
    hts_cache_reconcile(opt, CACHE_RECONCILE_ROLLBACK);

  return retcode;
}

// version 2 pour le reste

// Estimate transfer rate
// a little bit complex, but not too much
/*
  .. : idle
  ^  : event

  ----|----|----|----|----|----|----|----|---->
   1    2    3    4    5    6    7    8    9   time (seconds)
  ----|----|----|----|----|----|----|----|---->
  ^........^.........^.........^.........^.... timer 0
  ----^.........^.........^.........^......... timer 1
           0    1    0    1    0    1    0     timer N sets its statistics
      *         *         *         *          timer 0 resync timer 1

  Therefore, each seconds, we resync the transfer rate with 2-seconds

*/
static void engine_stats_reset_counters(void) {
  HTS_STAT.stat_nsocket = HTS_STAT.stat_errors = HTS_STAT.nbk = 0;
  HTS_STAT.nb = 0;
}

static hts_boolean engine_stats(void) {
  const LLint recv = hts_stat_recv_publish();

  engine_stats_reset_counters();
  if (recv > 2048) {
    TStamp cdif = mtime_monotonic();
    int i;

    for(i = 0; i < 2; i++) {
      if ((cdif - HTS_STAT.istat_timestart[i]) >= 2000) {
        TStamp dif;

        dif = cdif - HTS_STAT.istat_timestart[i];
        if ((TStamp) (dif / 1000) > 0) {
          LLint byt = (recv - HTS_STAT.istat_bytes[i]);

          HTS_STAT.rate = (LLint) ((TStamp) ((TStamp) byt / (dif / 1000)));
          HTS_STAT.istat_idlasttimer = i;       // this timer recently sets the stats
          //
          HTS_STAT.istat_bytes[i] = recv;
          HTS_STAT.istat_timestart[i] = cdif;
        }
        return HTS_TRUE; /* refreshed */
      }
    }

    // resynchronization between timer 0 (master) and 1 (slave)
    // timer #0 resync timer #1 when reaching 1 second limit
    if (HTS_STAT.istat_reference01 != HTS_STAT.istat_timestart[0]) {
      if ((cdif - HTS_STAT.istat_timestart[0]) >= 1000) {
        HTS_STAT.istat_bytes[1] = recv;
        HTS_STAT.istat_timestart[1] = cdif;
        HTS_STAT.istat_reference01 = HTS_STAT.istat_timestart[0];
      }
    }
  }
  return HTS_FALSE;
}

hts_boolean engine_stats_tick(unsigned int *calls) {
  if ((*calls)++ % HTS_STATS_TICK == 0)
    return engine_stats();
  engine_stats_reset_counters();
  return HTS_FALSE;
}

#define _FILTERS     (*opt->filters.filters)
#define _FILTERS_PTR (opt->filters.filptr)
#define _ROBOTS      ((robots_wizard*)opt->robotsptr)

// bannir host (trop lent etc)
void host_ban(httrackp *opt, cache_back *cache, int ptr, struct_back *sback,
              const char *host) {
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;

  int i;

  filters_make_room(opt, 1);
  // ban the host
  assertf((*_FILTERS_PTR) < opt->maxfilter);
  if (*_FILTERS_PTR < opt->maxfilter) {
    char BIGSTK rule[HTS_FILTER_SLOT_SIZE + 4];
    htsbuff fb = htsbuff_array(rule);

    // forbid host/*, with any '*' of the host escaped
    hts_wizard_answer_filter(&fb, 0, HTS_WIZARD_IGNORE_HOST, host, "/",
                             HTS_FALSE);
    if (fb.len != 0 && filters_insert(opt, *_FILTERS_PTR, rule) &&
        opt->hash != NULL)
      coucal_write(opt->hash->ban_rules, rule, 1);
  }
  /* new.lst will lack this host's links, which says nothing about the site */
  if (!opt->links_unqueued && cache_may_hold_host(cache, host))
    opt->links_unqueued = HTS_TRUE;
  // oups
  if (strlen(host) <= 1) {      // euhh?? longueur <= 1
    if (strcmp(host, "file://")) {
      //## if (host[0]!=lOCAL_CHAR) {  // pas local
      hts_log_print(opt, LOG_PANIC,
                    "PANIC! HostCancel detected memory leaks [char %d]",
                    host[0]);
      return;                   // purée
    }
  }
  // couper connexion
  for(i = 0; i < back_max; i++) {
    if (back_holds_transfer(&back[i]))
      /* host is a bare name and an FTP url_adr keeps its scheme, so no FTP slot
         matches here, and none may, because its worker is still writing it. */
      if (hts_streq_ci(back[i].url_adr, host)) {
        back[i].status = 0;     // terminé
        back_set_finished(opt, sback, i);
        if (back[i].r.soc != INVALID_SOCKET)
          deletehttp(&back[i].r);
        back[i].r.soc = INVALID_SOCKET;
        back[i].r.statuscode = STATUSCODE_TIMEOUT;      // timeout (peu importe si c'est un traffic jam)
        strcpybuff(back[i].r.msg, "Link Cancelled by host control");
        hts_log_print(opt, LOG_DEBUG, "Shutdown: %s%s",
                      adr_nologin(opt, back[i].url_adr), back[i].url_fil);
      }
  }

  // cancel the host's links, whatever their address length
  for (i = 0; i < opt->lien_tot; i++) {
    if (hts_streq_ci(jump_identification_const(heap_at(opt, i)->adr), host)) {
      hts_log_print(opt, LOG_DEBUG, "Cancel: %s%s",
                    adr_nologin(opt, heap_at(opt, i)->adr),
                    heap_at(opt, i)->fil);
      /* refused, unless a request already sent later counts it failed */
      hts_patterns_link_refused(opt, i, HTS_REFUSAL_HOST_BANNED);
      // keep the hash entry, so meeting the link again re-checks its save name
      hts_invalidate_link(opt, i);
    }
  }
}

hts_boolean hts_is_ban_rule(const httrackp *opt, const char *rule) {
  intptr_t unused;

  return opt->hash != NULL && rule != NULL &&
         coucal_read(opt->hash->ban_rules, rule, &unused);
}

hts_boolean filters_may_grow(int maxfilter) {
  return maxfilter <= HTS_FILTERS_MAX;
}

hts_boolean filters_grow(httrackp *opt, int n) {
  if (*opt->filters.filptr + n >= opt->maxfilter &&
      filters_may_grow(opt->maxfilter)) {
    if (filters_init(opt->filters.filters, opt->maxfilter + HTS_FILTERSINC,
                     HTS_FILTERSINC) == 0) {
      printf("PANIC! : Too many filters : >%d [%d]\n", *opt->filters.filptr,
             __LINE__);
      fflush(stdout);
      hts_log_print(opt, LOG_PANIC, "Too many filters, giving up..(>%d)",
                    *opt->filters.filptr);
      hts_log_print(
          opt, LOG_INFO,
          "To avoid that: use #F option for more filters (example: -#F5000)");
      return HTS_FALSE;
    }
    opt->maxfilter += HTS_FILTERSINC;
  }
  return HTS_TRUE;
}

void filters_make_room(httrackp *opt, int n) {
  if (!filters_grow(opt, n))
    assertf("too many filters - giving up" == NULL);
}

void hts_url_forms(hts_buf nologin, hts_buf full, const char *adr,
                   const char *fil) {
  const char *const path = *fil != '\0' ? fil : "/";

  assertf(hts_buf_printf(nologin, "%s%s%s", jump_identification_const(adr),
                         *path != '/' ? "/" : "", path));
  assertf(hts_url_absolute(full, adr, path));
}

int filters_match_url(char **filters, int nfil, const char *adr,
                      const char *fil, int *depth) {
  /* adr and fil each come from a HTS_URLMAXSIZE * 2 array */
  char BIGSTK l[HTS_URLMAXSIZE * 4 + 16], lfull[HTS_URLMAXSIZE * 4 + 16];

  hts_url_forms(HTS_BUF(l), HTS_BUF(lfull), adr, fil);
  return fa_strjoker_dual(HTS_JOKER_URL, filters, nfil, lfull, l, NULL, NULL,
                          depth);
}

/* Does the whole rule array refuse queued link lpos? Sets *rule, if not NULL,
   to the index of the rule that decides. */
static hts_boolean queued_link_refused_(httrackp *opt, int lpos, int *rule) {
  const lien_url *const link = heap_at(opt, lpos);

  /* robots.txt is never filtered, as at startup */
  return link->pass2 != -1 && strcmp(link->fil, "/robots.txt") != 0 &&
         filters_match_url(*opt->filters.filters, *opt->filters.filptr,
                           link->adr, link->fil, rule) == -1;
}

/* Insert rule at the end of the layer [first, first + *count). */
static hts_boolean filters_append_layer_(httrackp *opt, int first, int *count,
                                         const char *rule) {
  filters_make_room(opt, 1);
  if (!filters_insert(opt, first + *count, rule))
    return HTS_FALSE;
  (*count)++;
  return HTS_TRUE;
}

/* Cancel queued link i, unless its transfer has started or it is written to
   disk already. Returns HTS_TRUE if it was cancelled. */
static hts_boolean live_cancel_link_(httrackp *opt, struct_back *sback, int i) {
  int b = back_index_peek(opt, sback, heap_at(opt, i)->adr,
                          heap_at(opt, i)->fil, heap_at(opt, i)->sav);

  /* load a stored result only if a slot is free */
  if (b == sback->count) {
    if (back_search_quick(sback) < 0)
      return HTS_FALSE;
    b = back_index(opt, sback, heap_at(opt, i)->adr, heap_at(opt, i)->fil,
                   heap_at(opt, i)->sav);
  }
  if (b >= 0) {
    const lien_back *const slot = &sback->lnk[b];

    /* the sav test rejects a slot matched on adr and fil alone */
    if (back_status(slot) != STATUS_READY || slot->r.is_write ||
        slot->testmode || strcmp(slot->url_sav, heap_at(opt, i)->sav) != 0)
      return HTS_FALSE;
    /* no cache: a dropped page must not be recorded as fetched */
    back_delete(opt, NULL, sback, b);
  }
  hts_log_print(opt, LOG_DEBUG, "Cancel: %s%s",
                adr_nologin(opt, heap_at(opt, i)->adr), heap_at(opt, i)->fil);
  hts_patterns_refused(opt, heap_at(opt, i)->adr, heap_at(opt, i)->fil,
                       HTS_REFUSAL_FILTER);
  hts_invalidate_link(opt, i);
  /* the main loop takes every cancelled link out of this count */
  HTS_STAT.stat_background++;
  return HTS_TRUE;
}

/* Is rule r new in this change? A rule the old layer already held is not, so
   resending it drops no link. */
static hts_boolean live_rule_is_new_(httrackp *opt, int r, int first_new,
                                     int end, int first_add, char **old) {
  const char *const rule = (*opt->filters.filters)[r];
  size_t k;

  if (r < first_new || r >= end)
    return HTS_FALSE;
  if (r >= first_add)
    return HTS_TRUE;
  /* without the old rules, keep the link rather than guess */
  for (k = 0; old != NULL && old[k] != NULL; k++) {
    if (strcmp(old[k], rule) == 0)
      return HTS_FALSE;
  }
  return old != NULL;
}

/* Replace the layer [first, first + *count) with set when not NULL, append
   adds, then drop the queued links after ptr that the change makes refused.
   Takes set and adds. */
static hts_live_counts live_change_(httrackp *opt, struct_back *sback, int ptr,
                                    int first, int *count, char **set,
                                    char **adds) {
  char **old = NULL;
  hts_boolean *was_refused = NULL;
  const int queued = opt->lien_tot - (ptr + 1);
  hts_live_counts counts = {0, 0, 0};
  int first_new, first_add, i;
  size_t k;

  /* A start URL, added URL or +mime: accept may sit queued though the rules
     refuse it. Only a new rule may drop it. ptr is being fetched or parsed. */
  if (queued > 0) {
    was_refused = calloct(queued, sizeof(*was_refused));
    if (was_refused == NULL)
      hts_log_print(opt, LOG_WARNING, "No memory to drop queued links");
    for (i = 0; was_refused != NULL && i < queued; i++)
      was_refused[i] = queued_link_refused_(opt, ptr + 1 + i, NULL);
  }
  /* the rules this change inserts end the layer */
  first_new = first + (set != NULL ? 0 : *count);
  if (set != NULL) {
    /* old rules tell a resent rule from a new one */
    old = (char **) calloct(*count + 1, sizeof(char *));
    for (i = 0; old != NULL && i < *count; i++) {
      old[i] = strdupt((*opt->filters.filters)[first + i]);
      if (old[i] == NULL) {
        hts_addurl_free(old); /* NULL-terminated, as calloct zeroed it */
        old = NULL;
      }
    }
    filters_remove(opt, first, *count);
    *count = 0;
    for (k = 0; set[k] != NULL; k++)
      if (filters_append_layer_(opt, first, count, set[k]))
        counts.set++;
  }
  first_add = first + *count;
  for (k = 0; adds != NULL && adds[k] != NULL; k++) {
    if (filters_append_layer_(opt, first, count, adds[k])) {
      hts_log_print(opt, LOG_NOTICE, "Scan rule added by user: %s", adds[k]);
      counts.added++;
    }
  }
  hts_addurl_free(set); /* frees any NULL-terminated string list */
  hts_addurl_free(adds);
  for (i = 0; was_refused != NULL && i < queued; i++) {
    int rule = 0;

    if (queued_link_refused_(opt, ptr + 1 + i, &rule) &&
        (!was_refused[i] ||
         live_rule_is_new_(opt, rule, first_new, first + *count, first_add,
                           old)) &&
        live_cancel_link_(opt, sback, ptr + 1 + i))
      counts.dropped++;
  }
  freet(was_refused);
  hts_addurl_free(old);
  return counts;
}

hts_live_counts hts_apply_live_filters(httrackp *opt, struct_back *sback,
                                       int ptr) {
  char **set, **rules;
  hts_live_counts counts;

  /* take both under one lock, so a set lands before later adds */
  hts_mutexlock(&opt->state.lock);
  set = opt->live_filters_set;
  opt->live_filters_set = NULL;
  rules = opt->live_filters;
  opt->live_filters = NULL;
  hts_mutexrelease(&opt->state.lock);
  if (set == NULL && rules == NULL) {
    const hts_live_counts none = {0, 0, 0};

    return none;
  }
  counts = live_change_(opt, sback, ptr, opt->wizard_filters,
                        &opt->user_filters, set, rules);
  if (set != NULL)
    hts_log_print(opt, LOG_NOTICE,
                  "%d scan rule(s) set and %d added by user, %d queued link(s) "
                  "dropped",
                  counts.set, counts.added, counts.dropped);
  else
    hts_log_print(opt, LOG_NOTICE,
                  "%d scan rule(s) added by user, %d queued link(s) dropped",
                  counts.added, counts.dropped);
  return counts;
}

hts_live_counts hts_set_control_filters(httrackp *opt, struct_back *sback,
                                        int ptr, int *count, char **rules) {
  return live_change_(opt, sback, ptr, opt->wizard_filters + opt->user_filters,
                      count, rules, NULL);
}

void filters_bind(httrackp *opt, char ***ptrfilters, int *filptr) {
  opt->filters.filters = ptrfilters;
  opt->filters.filptr = filptr;
  opt->wizard_filters = 0;
  opt->user_filters = 0;
}

/* A rule must fit both a slot and strjoker(), whatever the two caps become. */
enum {
  hts_filter_maxlen_matches = 1 / (HTS_FILTER_MAXLEN <= STRJOKER_MAXLEN),
  hts_filter_maxlen_fits = 1 / (HTS_FILTER_MAXLEN < HTS_FILTER_SLOT_SIZE)
};

hts_boolean filters_insert(httrackp *opt, int pos, const char *pattern) {
  char **const filters = *opt->filters.filters;
  const size_t len = strlen(pattern);
  int i;

  assertf(pos >= 0 && pos <= *opt->filters.filptr);
  if (len > HTS_FILTER_MAXLEN) {
    hts_log_print(opt, LOG_WARNING,
                  "Filter rule dropped: %d bytes is past the %d-byte limit, so "
                  "it could never match: %s",
                  (int) len, (int) HTS_FILTER_MAXLEN, pattern);
    return HTS_FALSE;
  }
  if (*opt->filters.filptr + 1 >= opt->maxfilter) {
    hts_log_print(
        opt, LOG_WARNING,
        "Filter rule dropped: the filter list is full at %d rules: %s",
        *opt->filters.filptr, pattern);
    return HTS_FALSE;
  }
  for (i = *opt->filters.filptr; i > pos; i--)
    strlcpybuff(filters[i], filters[i - 1], HTS_FILTER_SLOT_SIZE);
  strlcpybuff(filters[pos], pattern, HTS_FILTER_SLOT_SIZE);
  (*opt->filters.filptr)++;
  assertf((*opt->filters.filptr) < opt->maxfilter);
  return HTS_TRUE;
}

void filters_remove(httrackp *opt, int pos, int n) {
  char **const filters = *opt->filters.filters;
  int i;

  assertf(pos >= 0 && n >= 0 && n <= *opt->filters.filptr - pos);
  /* copying a slot onto itself would empty it */
  if (n == 0)
    return;
  for (i = pos; i + n < *opt->filters.filptr; i++)
    strlcpybuff(filters[i], filters[i + n], HTS_FILTER_SLOT_SIZE);
  *opt->filters.filptr -= n;
}

int filters_init(char ***ptrfilters, int maxfilter, int filterinc) {
  char **filters = *ptrfilters;
  int filter_max = hts_max_int(maxfilter, 128);
  int i;

  if (filters == NULL) {
    filters = (char **) calloct(filter_max + 2, sizeof(char *));
    if (filters == NULL)
      return 0;
    filters[0] = (char *) calloct(filter_max + 2, HTS_FILTER_SLOT_SIZE);
    if (filters[0] == NULL) {
      freet(filters);
      return 0;
    }
  } else {
    char **const grown =
        (char **) realloct(filters, sizeof(char *) * (filter_max + 2));
    char *slots;

    if (grown == NULL)
      return 0;
    filters = grown;
    *ptrfilters = filters;
    slots = (char *) realloct(filters[0],
                              (size_t) (filter_max + 2) * HTS_FILTER_SLOT_SIZE);
    // The old slots and their pointers stay valid, so the list is unchanged.
    if (slots == NULL)
      return 0;
    filters[0] = slots;
  }
  // Slot filter_max is the guard.
  for (i = 0; i <= filter_max; i++)
    filters[i] = filters[0] + (size_t) i * HTS_FILTER_SLOT_SIZE;
  for (i = filterinc == 0 || filterinc > filter_max ? 0
                                                    : filter_max - filterinc;
       i <= filter_max; i++)
    filters[i][0] = '\0';
  *ptrfilters = filters;
  return filter_max;
}

static int mkdir_compat(const char *pathname) {
#ifdef _WIN32
  return mkdir(pathname);
#else
  return mkdir(pathname, HTS_ACCESS_FOLDER);
#endif
}

/* path must end with "/" or with the finename (/tmp/bar/ or /tmp/bar/foo.zip) */
/* Note: preserve errno */
hts_boolean dir_exists(const char *path) {
  const int err = errno;
  STRUCT_STAT st;
  char BIGSTK file[HTS_URLMAXSIZE * 2];
  int i = 0;

  if (strnotempty(path) == 0) {
    return 0;
  }
  if (strlen(path) > HTS_URLMAXSIZE) {
    return 0;
  }

  /* Get a copy */
  strcpybuff(file, path);
#ifdef _WIN32
  /* To system name */
  for(i = 0; file[i] != 0; i++) {
    if (file[i] == '/') {
      file[i] = PATH_SEPARATOR;
    }
  }
#endif
  /* Get prefix (note: file can not be empty here) */
  for(i = (int) strlen(file) - 1; i > 0 && file[i] != PATH_SEPARATOR; i--) ;
  for(; i > 0 && file[i] == PATH_SEPARATOR; i--) ;
  file[i + 1] = '\0';

  /* Check the final dir */
  if (STAT(file, &st) == 0 && S_ISDIR(st.st_mode)) {
    return 1;                   /* EXISTS */
  }
  errno = err;
  return 0;                     /* DOES NOT EXIST */
}

/* Is there something at file? Sets *mode to its st_mode when there is. */
static hts_boolean structcheck_stat(const char *file, hts_boolean utf8,
                                    int *mode) {
  STRUCT_STAT st;
  struct stat st_ansi;

  if (utf8 ? STAT(file, &st) != 0 : stat(file, &st_ansi) != 0)
    return HTS_FALSE;
  *mode = (int) (utf8 ? st.st_mode : st_ansi.st_mode);
  return HTS_TRUE;
}

/* Finds a free "<file>~.txt" or "<file>~N.txt"; sets errno when none fits.
   No link is saved under such a name (see url_savename), so none resumes it. */
static hts_boolean structcheck_aside(hts_buf aside, const char *file,
                                     hts_boolean utf8) {
  int i;

  for (i = 0; i < 100; i++) {
    int mode;

    if (!(i == 0 ? hts_buf_printf(aside, "%s~.txt", file)
                 : hts_buf_printf(aside, "%s~%d.txt", file, i))) {
      errno = ENAMETOOLONG;
      return HTS_FALSE;
    }
    if (!structcheck_stat(aside.p, utf8, &mode))
      return HTS_TRUE;
  }
  errno = EEXIST;
  return HTS_FALSE;
}

static int structcheck_mkdir(const char *file, hts_boolean utf8) {
  return utf8 ? MKDIR(file) : mkdir_compat(file);
}

/* path ends with "/" or a file name. utf8 selects UTF-8 calls over ANSI. */
static int structcheck_impl(const char *path, hts_boolean utf8) {
  int mode;
  char BIGSTK tmpbuf[HTS_URLMAXSIZE * 2];
  char BIGSTK file[HTS_URLMAXSIZE * 2];
  int i = 0;
  size_t top;

  if (strnotempty(path) == 0)
    return 0;
  if (strlen(path) > HTS_URLMAXSIZE) {
    errno = EINVAL;
    return -1;
  }

  /* Get a copy */
  strcpybuff(file, path);
#ifdef _WIN32
  /* To system name */
  for(i = 0; file[i] != 0; i++) {
    if (file[i] == '/') {
      file[i] = PATH_SEPARATOR;
    }
  }
#endif
  /* Get prefix (note: file can not be empty here) */
  for(i = (int) strlen(file) - 1; i > 0 && file[i] != PATH_SEPARATOR; i--) ;
  if (file[i] != PATH_SEPARATOR) /* a bare file name has no directory */
    return 0;
  for(; i > 0 && file[i] == PATH_SEPARATOR; i--) ;
  file[i + 1] = '\0';

  /* First check the final dir */
  if (structcheck_stat(file, utf8, &mode) && S_ISDIR(mode)) {
    return 0;                   /* OK */
  }

  /* Start from the beginning */
  i = 0;

  /* Skip irrelevant part (the root slash, or the drive path) */
#ifdef _WIN32
  if (file[0] != 0 && file[1] == ':') { /* f:\ */
    i += 2;
    if (file[i] == PATH_SEPARATOR) {    /* f:\ */
      i++;
    }
  } else if (file[0] == PATH_SEPARATOR && file[1] == PATH_SEPARATOR) {  /* \\mch */
    int j;

    i += 2;
    // skip machine and first dir (share) or we'll have troubles (TomZ)
    for(j = 0; j < 2; j++) {
      // skip segment
      for(; file[i] != '\0' && file[i] != PATH_SEPARATOR; i++) ;
      // skip final separator
      if (file[i] == PATH_SEPARATOR) {  /* f:\ */
        i++;
      }
    }
  }
#endif

  /* Start the walk at the deepest existing component, not the root. */
  for (top = strlen(file);;) {
    size_t cut = top;
    hts_boolean exists;

    while (cut > (size_t) i && file[cut - 1] != PATH_SEPARATOR)
      cut--;
    while (cut > (size_t) i && file[cut - 1] == PATH_SEPARATOR)
      cut--;
    if (cut <= (size_t) i)
      break;
    file[cut] = '\0';
    exists = structcheck_stat(file, utf8, &mode);
    file[cut] = PATH_SEPARATOR;
    if (exists) {
      /* walk a file again so it gets moved aside */
      if (!S_ISDIR(mode))
        while (cut > (size_t) i && file[cut - 1] != PATH_SEPARATOR)
          cut--;
      i = (int) cut;
      break;
    }
    top = cut;
  }

  /* Check paths */
  for (;;) {
    char end_char;

    /* Go to next path */

    /* Skip separator(s) */
    for(; file[i] == PATH_SEPARATOR; i++) ;
    /* Next separator */
    for(; file[i] != 0 && file[i] != PATH_SEPARATOR; i++) ;

    /* Check */
    end_char = file[i];
    if (end_char != 0) {
      file[i] = '\0';
    }
    if (structcheck_stat(file, utf8, &mode)) {
      if (!S_ISDIR(mode)) {
#if HTS_REMOVE_ANNOYING_INDEX
        /* Regular file in place: move it and create directory */
        if (S_ISREG(mode)) {
          /* the path-length guard above does not bound this */
          if (!structcheck_aside(HTS_BUF(tmpbuf), file, utf8))
            return -1;
          if ((utf8 ? RENAME(file, tmpbuf) : rename(file, tmpbuf)) != 0) {
            return -1;
          }
          if (structcheck_mkdir(file, utf8) != 0) { /* Can't create directory */
            return -1;
          }
        }
#else
#error Not implemented
#endif
      }
    } else { /* Nothing exists ; create directory */
      if (structcheck_mkdir(file, utf8) != 0) { /* Can't create directory */
        return -1;
      }
    }
    if (end_char == 0) {        /* End */
      break;
    } else {
      file[i] = end_char;       /* Restore / */
    }
  }
  return 0;
}

/* path is ANSI. */
HTSEXT_API int structcheck(const char *path) {
  return structcheck_impl(path, HTS_FALSE);
}

/* Note: UTF-8 */
HTSEXT_API int structcheck_utf8(const char *path) {
  return structcheck_impl(path, HTS_TRUE);
}

/* Save body as s: 0 on success, -1 with errno set on failure. */
int filesave(httrackp *opt, hts_span body, const char *s, const char *url_adr,
             const char *url_fil) {
  FILE *const fp = filecreate(&opt->state.strc, s);

  if (fp == NULL)
    return -1;
  return hts_write_and_close(fp, body) ? 0 : -1;
}

/* We should stop */
int check_fatal_io_errno(void) {
  switch (errno) {
#ifdef EMFILE
  case EMFILE:                 /* Too many open files */
#endif
#ifdef ENOSPC
  case ENOSPC:                 /* No space left on device */
#endif
#ifdef EROFS
  case EROFS:                  /* Read-only file system */
#endif
#ifdef EDQUOT
  case EDQUOT: /* Disk quota exceeded */
#endif
    return 1;
    break;
  }
  return 0;
}

void hts_io_fatal_abort(httrackp *opt) {
  hts_log_print(opt, LOG_ERROR,
                "Mirror aborted: disk full or filesystem problems");
  hts_store_release_int(&opt->state.exit_xh, -1);
}

/* Create the UTF-8 '/'-separated file s for writing, and list it in strc. An
   over-long s fails to open rather than aborting. */
FILE *filecreate(filenote_strc * strc, const char *s) {
  char BIGSTK fname[HTS_URLMAXSIZE * 2];
  FILE *fp;
  int last_errno = 0;

  if (strc != NULL) {
    filenote(strc, s, NULL);
  }
  fconv(fname, sizeof(fname), s);

  /* Try to open the file */
  fp = FOPEN(fname, "wb");

  /* Error ? Check the directory structure and retry. */
  if (fp == NULL) {
    last_errno = errno;
    if (structcheck_utf8(s) != 0) {
      last_errno = errno;
    } else {
      const size_t len = strlen(fname);

      last_errno = 0;
      /* rmdir clears an empty directory left at the name, never a full one */
      if (len != 0 && fname[len - 1] != PATH_SEPARATOR)
        (void) RMDIR(fname);
    }
    fp = FOPEN(fname, "wb");
  }
  if (fp == NULL && last_errno != 0) {
    errno = last_errno;
  }
#ifndef _WIN32
  /* fchmod, because a symlinked name would chmod its target */
  if (fp != NULL)
    (void) fchmod(fileno(fp), HTS_ACCESS_FILE);
#endif
  return fp;
}

/* Open the '/'-separated file s for appending, and list it in strc. */
FILE *fileappend(filenote_strc * strc, const char *s) {
  char BIGSTK fname[HTS_URLMAXSIZE * 2];
  FILE *fp;

  filenote(strc, s, NULL);
  fconv(fname, sizeof(fname), s);
  fp = FOPEN(fname, "ab");

#ifndef _WIN32
  if (fp != NULL)
    (void) fchmod(fileno(fp), HTS_ACCESS_FILE);
#endif

  return fp;
}

// create an empty file
int filecreateempty(filenote_strc * strc, const char *filename) {
  FILE *fp;

  fp = filecreate(strc, filename);      // filenote & co
  if (fp) {
    fclose(fp);
    return 1;
  } else
    return 0;
}

void hts_savename_listed(const char *root, const char *s, hts_buf dest) {
  char catbuff[CATBUFF_SIZE];

  hts_buf_cpy(dest, fslash(HTS_BUF(catbuff), s));
  if (strnotempty(root) &&
      strncmp(fslash(HTS_BUF(catbuff), root), dest.p, strlen(root)) == 0) {
    hts_buf_cpy(dest, s + strlen(root));
  }
}

// noter fichier
void filenote(filenote_strc *strc, const char *s, filecreate_params *params) {
  if (params) {
    strcpybuff(strc->path, params->path);
    strc->lst = params->lst;
  } else if (strc->lst) {
    char BIGSTK savelst[HTS_URLMAXSIZE * 2];

    hts_savename_listed(strc->path, s, HTS_BUF(savelst));
    fprintf(strc->lst, "[%s]" LF, savelst);
    fflush(strc->lst);
  }
}

/* FTP transfers note their files from a thread of their own. */
static htsmutex owned_mutex = HTSMUTEX_INIT;

/* The key of save: '/' separators, without empty or "." components. */
static void owned_key(const char *save, String *key) {
  const char *p = save;
  hts_boolean sep = *p == '/' || *p == '\\';

  StringClear(*key);
  while (*p != '\0') {
    const char *const start = p;
    size_t len;

    while (*p != '\0' && *p != '/' && *p != '\\')
      p++;
    len = (size_t) (p - start);
    if (*p != '\0')
      p++;
    if (len == 0 || (len == 1 && start[0] == '.'))
      continue;
    if (sep)
      StringAddchar(*key, '/');
    StringMemcat(*key, start, len);
    sep = HTS_TRUE;
  }
}

/* Start an empty record for the mirror about to run. */
static void owned_begin(httrackp *opt) {
  coucal files = coucal_new(0);

  hts_mutexlock(&owned_mutex);
  coucal_delete((coucal *) &opt->owned_files);
  opt->owned_files = files;
  hts_mutexrelease(&owned_mutex);
}

void hts_owned_end(httrackp *opt) {
  hts_mutexlock(&owned_mutex);
  coucal_delete((coucal *) &opt->owned_files);
  hts_mutexrelease(&owned_mutex);
}

/* Set the claims in set and clear those in clear. */
static void owned_update(httrackp *opt, const char *save, intptr_t set,
                         intptr_t clear) {
  String key = STRING_EMPTY;

  if (save == NULL || save[0] == '\0')
    return;
  owned_key(save, &key);
  hts_mutexlock(&owned_mutex);
  if (opt->owned_files != NULL) {
    const coucal files = (coucal) opt->owned_files;
    intptr_t claims = 0;

    (void) !coucal_read(files, StringBuff(key), &claims);
    claims = (claims | set) & ~clear;
    if (claims != 0)
      coucal_write(files, StringBuff(key), claims);
    else
      (void) !coucal_remove(files, StringBuff(key));
  }
  hts_mutexrelease(&owned_mutex);
  StringFree(key);
}

void hts_owned_note(httrackp *opt, const char *save, hts_owned_claim claim) {
  owned_update(opt, save, (intptr_t) claim, 0);
}

void hts_owned_withdraw(httrackp *opt, const char *save) {
  owned_update(opt, save, 0, HTS_OWNED_THIS_RUN);
}

/* Is save one of the engine's own files: the --cookies-file jar, or an
   hts_engine_name_len() file right inside an -O folder or the working folder?
   A link's save name reaches them in a layout without the host folder, under
   any spelling of the folder, so files are compared, not names. Over-refusing
   a page's hts-* file costs only its inlining. */
static hts_boolean owned_engine_file(httrackp *opt, const char *save) {
  const char *const roots[] = {StringBuff(opt->path_log),
                               StringBuff(opt->path_html), ""};
  const char *name = save;
  const char *p;
  char BIGSTK dir[HTS_URLMAXSIZE * 2];
  size_t i;

  if (StringNotEmpty(opt->cookies_file) &&
      hts_same_file(save, StringBuff(opt->cookies_file)))
    return HTS_TRUE;
  for (p = save; *p != '\0'; p++)
    if (*p == '/' || *p == '\\')
      name = p + 1;
  if (hts_engine_name_len(name) == 0)
    return HTS_FALSE;
  if (hts_dirname_of(HTS_BUF(dir), save) == NULL)
    strcpybuff(dir, ".");
  for (i = 0; i < sizeof(roots) / sizeof(roots[0]); i++)
    if (hts_same_file(dir, roots[i][0] != '\0' ? roots[i] : "."))
      return HTS_TRUE;
  return HTS_FALSE;
}

/* Does the running mirror vouch for the file save? */
static hts_boolean hts_owned_file(httrackp *opt, const char *save) {
  String key = STRING_EMPTY;
  hts_boolean owned;

  if (save == NULL || save[0] == '\0')
    return HTS_FALSE;
  if (owned_engine_file(opt, save))
    return HTS_FALSE;
  owned_key(save, &key);
  hts_mutexlock(&owned_mutex);
  if (opt->owned_files != NULL)
    owned = coucal_exists((coucal) opt->owned_files, StringBuff(key))
                ? HTS_TRUE
                : HTS_FALSE;
  else /* a mirror whose record could not be made trusts nothing */
    owned = opt->hash == NULL ? HTS_TRUE : HTS_FALSE;
  hts_mutexrelease(&owned_mutex);
  StringFree(key);
  return owned;
}

hts_boolean hts_owned_existing(httrackp *opt, const char *save) {
  return hts_owned_file(opt, save) && fexist_utf8(save);
}

/* Note: utf-8 */
void file_notify(httrackp * opt, const char *adr, const char *fil,
                 const char *save, int create, int modify, int not_updated) {
  /* A resume, or a file merely found in place, claims nothing: nothing says
     where the bytes it holds came from. */
  if (create)
    hts_owned_note(opt, save, HTS_OWNED_THIS_RUN);
  else if (not_updated)
    hts_owned_note(opt, save, HTS_OWNED_EARLIER);
  hts_manifest_listed(opt, save);
  hts_changes_notify(opt, adr, fil, save,
                     (create || modify) ? HTS_TRUE : HTS_FALSE,
                     not_updated ? HTS_TRUE : HTS_FALSE);
  RUN_CALLBACK6(opt, filesave2, adr, fil, save, create, modify, not_updated);
}

// executer commande utilisateur
void usercommand(httrackp * opt, int _exe, const char *_cmd, const char *file,
                 const char *adr, const char *fil) {
  usercommand_strc *strc = &opt->state.usercmd;

  /* Callback */
  if (_exe) {
    strcpybuff(strc->cmd, _cmd);
    if (strnotempty(strc->cmd))
      strc->exe = _exe;
    else
      strc->exe = 0;
  }

  mimehtml_add_file(opt, file, adr, fil);

  /* a name the crawl did not write may hold the jar or a file of the user */
  if (file == NULL || !strnotempty(file) || !hts_owned_file(opt, file))
    return;
  RUN_CALLBACK1(opt, filesave, file);
  if (strc->exe && strnotempty(strc->cmd)) {
    const int status = usercommand_exe(opt, strc->cmd, file);

    /* -1 was logged by usercommand_exe() */
    if (status > 0)
      hts_log_print(opt, LOG_WARNING,
                    "User command exited with status %d: %.64s", status,
                    strc->cmd);
  }
}

// Count one log event, whether or not a log file is open (#1681).
void fspc_count(httrackp *opt, const char *type) {
  fspc_strc *const strc = (opt != NULL) ? &opt->state.fspc : NULL;

  if (strc == NULL || type == NULL)
    return;
  /* any thread may log, while the crawl thread reads the counts */
  if (strcmp(type, "warning") == 0)
    hts_increment_int(&strc->warning);
  else if (strcmp(type, "error") == 0 || strcmp(type, "panic") == 0)
    hts_increment_int(&strc->error);
  else if (strcmp(type, "info") == 0)
    hts_increment_int(&strc->info);
}

void fspc(FILE *fp, const char *type) {
  char s[256];
  time_t tt;
  struct tm tmv;

  tt = time(NULL);
  if (!hts_localtime(tt, &tmv)) {
    int localtime_returned_null = 0;

    assertf(localtime_returned_null);
  }
  strftime(s, 250, "%H:%M:%S", &tmv);
  if (strnotempty(type))
    fprintf(fp, "%s\t%c%s: \t", s, hichar(*type), type + 1);
  else
    fprintf(fp, "%s\t \t", s);
}

int fspc_get(httrackp *opt, const char *type) {
  fspc_strc *const strc = (opt != NULL) ? &opt->state.fspc : NULL;

  if (strc == NULL || type == NULL)
    return 0;
  if (strcmp(type, "warning") == 0)
    return hts_load_acquire_int(&strc->warning);
  if (strcmp(type, "error") == 0)
    return hts_load_acquire_int(&strc->error);
  if (strcmp(type, "info") == 0)
    return hts_load_acquire_int(&strc->info);
  return 0;
}

// ---
// sous routines liées au moteur et au backing

// supplemental links ready (done) after ptr or ready in background
static int backlinks_done(const struct_back *sback, lien_url **liens,
                          int lien_tot, int ptr) {
  int n = 0;

  // finalized in background
  n += HTS_STAT.stat_background;
  n += back_done_incache(sback);
  return n;
}

HTS_INLINE void back_fillmax(struct_back *sback, httrackp *opt,
                             cache_back *cache, int ptr, int numero_passe) {
  if (!hts_load_acquire_int(&opt->state.stop) &&
      back_incache(sback) < opt->maxcache)
    back_fill(sback, opt, cache, ptr, numero_passe);
}

/* The seed keeps the target stable within a gap and new per launch, because a
   per-call rand() biases the delay toward min_ms. It is not crypto. */
int hts_pause_target_ms(TStamp seed, int min_ms, int max_ms) {
  uint64_t z = (uint64_t) seed;

  if (max_ms <= min_ms)
    return min_ms;
  /* SplitMix64 finalizer: scrambles the low-entropy ms timestamp. */
  z += 0x9E3779B97F4A7C15ULL;
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
  z ^= z >> 31;
  return min_ms + (int) (z % (uint64_t) (max_ms - min_ms + 1));
}

void back_set_retry_after(struct_back *sback, httrackp *opt, int seconds) {
  const int cap = opt->max_retry_after > 0 ? opt->max_retry_after : 0;
  TStamp until;

  if (seconds > cap) {
    hts_log_print(
        opt, LOG_NOTICE,
        "Server asked to retry after %ds, waiting %ds (--max-retry-after)",
        seconds, cap);
    seconds = cap;
  } else if (seconds > 0) {
    hts_log_print(opt, LOG_NOTICE, "Waiting %ds before retrying (Retry-After)",
                  seconds);
  }
  if (seconds <= 0)
    return;
  until = mtime_local() + (TStamp) seconds * 1000;
  if (until > sback->retry_after_until)
    sback->retry_after_until = until;
}

int hts_connect_pace(httrackp *opt, int n, hts_boolean may_wait) {
  /* hts_setpause() holds every new request, but a stop outranks it */
  if (n > 0 && may_wait && hts_is_paused(opt))
    return 0;
  // connect limiter
  if (n > 0 && opt->maxconn > 0 && HTS_STAT.last_connect > 0) {
    TStamp opTime =
      HTS_STAT.last_request ? HTS_STAT.last_request : HTS_STAT.last_connect;
    TStamp cTime = mtime_local();
    TStamp lap = (cTime - opTime);
    /* floor the rate: the quotient must fit TStamp for any caller's value */
    TStamp minLap =
        (TStamp) (1000.0 / (opt->maxconn >= 1e-6f ? opt->maxconn : 1e-6f));

    if (lap < minLap) {
      n = 0;
    } else if (minLap != 0) {
      int nMax = (int) (lap / minLap);

      n = hts_min_int(n, nMax);
    }
  }

  // #185 randomized inter-file pause: non-blocking, one launch per gap
  if (n > 0 && may_wait && opt->pause_max_ms > 0 && HTS_STAT.last_connect > 0) {
    TStamp opTime =
        HTS_STAT.last_request ? HTS_STAT.last_request : HTS_STAT.last_connect;
    TStamp lap = mtime_local() - opTime;

    if (lap < hts_pause_target_ms(opTime, opt->pause_min_ms, opt->pause_max_ms))
      n = 0;
    else
      n = 1;
  }

  return n;
}

int back_pluggable_sockets_strict(struct_back *sback, httrackp *opt) {
  int n = opt->maxsoc - back_nsoc(sback);
  /* A stop outranks the delays below, which would otherwise swallow the user's
     Ctrl-C for as long as the server or --pause asked us to wait. */
  const hts_boolean may_wait = !hts_load_acquire_int(&opt->state.stop);

  // Retry-After: withhold launches until the delay the server asked for is up
  if (n > 0 && may_wait && sback->retry_after_until > 0) {
    if (mtime_local() < sback->retry_after_until)
      return 0;
    sback->retry_after_until = 0;
  }

  return hts_connect_pace(opt, n, may_wait);
}

/* One engine-loop tick: apply queued cancels and login reloads, refresh the
   transfer stats and the hts_get_transfers() and hts_get_stats_copy() copies,
   and run the loop callback for slot b (-1 = none). HTS_FALSE = the callback
   asked to abort. No caller holds a pointer into the bundles or the jar. */
hts_boolean hts_loop_tick(struct_back *sback, httrackp *opt, int b, int ptr) {
  /* here, so a reload lands in every wait a pause can park in */
  hts_live_login_apply(opt);
  /* here, so a command is read wherever a pause parks the crawl */
  hts_control_tick(opt, hts_max_int(0, opt->lien_tot - (ptr + 1)),
                   back_nsoc(sback));
  /* here, so a cancel also lands while the crawl waits for a socket (#2630) */
  back_apply_cancels(opt, sback);
  hts_security_caps_flush(opt);
  engine_stats();
  HTS_STAT.stat_nsocket = back_nsoc(sback);
  HTS_STAT.stat_errors = fspc_get(opt, "error");
  HTS_STAT.stat_warnings = fspc_get(opt, "warning");
  HTS_STAT.stat_infos = fspc_get(opt, "info");
  HTS_STAT.stat_transport_failures = opt->transport_failures;
  HTS_STAT.stat_mptcp_connections = opt->mptcp_connections;
  HTS_STAT.stat_mptcp_fallbacks = opt->mptcp_fallbacks;
  HTS_STAT.nbk = backlinks_done(sback, opt->liens, opt->lien_tot, ptr);
  HTS_STAT.nb = back_transferred(HTS_STAT.stat_bytes, sback);
  back_transfers_publish(opt, sback, b);
  hts_stats_publish(opt, ptr);
  return RUN_CALLBACK7(
             opt, loop, sback->lnk, sback->count, b, ptr, opt->lien_tot,
             (int) (time_local() - HTS_STAT.stat_timestart), &HTS_STAT)
             ? HTS_TRUE
             : HTS_FALSE;
}

/* Wait for a pluggable socket. */
hts_boolean hts_wait_available_socket(struct_back *sback, httrackp *opt,
                                      cache_back *cache, int ptr) {
  const int prev = opt->state._hts_in_html_parsing;

  while (back_pluggable_sockets_strict(sback, opt) <= 0) {
    opt->state._hts_in_html_parsing = 6;
    back_wait(sback, opt, cache, 0);
    (void) !hts_poll_abort_request(opt); /* a pause can hold this wait long */
    /* time limit (-E) exceeded, or an exit: stop waiting for a socket (#481) */
    if (!back_checkmirror(opt) || hts_is_exiting(opt))
      break;
    /* a paused crawl waits here, so --control and login reloads must apply */
    hts_control_apply(opt, sback, ptr, NULL, NULL);
    if (!hts_loop_tick(sback, opt, -1, ptr)) {
      hts_note_stop(&opt->state.exit_xh); /* mirror_next_link() logs it */
      opt->state._hts_in_html_parsing = prev;
      return HTS_FALSE;
    }
  }
  opt->state._hts_in_html_parsing = prev;
  return HTS_TRUE;
}

/* Fetch the pending robots.txt of adr for page ptr, until the deadline. */
static void robots_txt_fetch_now(httrackp *opt, struct_back *sback,
                                 cache_back *cache, int ptr, const char *adr,
                                 hts_mono deadline) {
  lien_back *const back = sback->lnk;
  /* robots.txt goes to the address the host was claimed under */
  const char *const probe =
      robots_probe((const robots_wizard *) opt->robotsptr, adr);
  int b;

  if (probe == NULL || !hts_wait_available_socket(sback, opt, cache, ptr) ||
      hts_run_is_ending(opt) ||
      back_add_if_not_exists(sback, opt, cache, probe, "/robots.txt", "",
                             heap_adr(opt, ptr), heap_fil(opt, ptr), 0,
                             NULL) == -1)
    return;
  b = back_index(opt, sback, probe, "/robots.txt", "");
  if (b < 0)
    return;
  hts_log_print(opt, LOG_INFO, "Reading robots.txt of %s first",
                adr_nologin(opt, probe));
  back_set_locked(sback, b);
  while (back_in_flight(&back[b])) {
    back_wait(sback, opt, cache, 0);
    (void) !hts_poll_abort_request(opt); /* hts_run_is_ending() acts on it */
    if (!hts_loop_tick(sback, opt, b, ptr)) {
      hts_log_print(opt, LOG_ERROR, "Exit requested by shell or user");
      hts_note_stop(&opt->state.exit_xh);
    }
    /* only peeks: the test that needs this robots.txt takes the Skip */
    if (opt->state._hts_cancel || !back_checkmirror(opt) ||
        hts_run_is_ending(opt) || !hts_mono_before(hts_mono_now(), deadline))
      break;
  }
  back_set_unlocked(sback, b);
  /* ^C waits for transfers in flight, so it must not wait for this one */
  if (back_in_flight(&back[b]) && hts_run_is_ending(opt)) {
    back_delete(opt, cache, sback, b);
    return;
  }
  /* the main loop takes over a transfer this wait gave up on */
  if (back_in_flight(&back[b]))
    return;
  /* the main loop logs what this parse drops, so it gets no opt */
  if (back[b].r.statuscode == HTTP_OK && back[b].r.adr != NULL) {
    robots_parse(NULL, (robots_wizard *) opt->robotsptr, adr,
                 hts_blk_body(&back[b].r), hts_buf_none(),
                 robots_keep_root(opt), hts_buf_none());
    robots_mark_loaded(opt, (robots_wizard *) opt->robotsptr, adr);
  } else if (robots_status_sets_none(back[b].r.statuscode)) {
    robots_mark_loaded(opt, (robots_wizard *) opt->robotsptr, adr);
  }
  robots_answered((robots_wizard *) opt->robotsptr, probe);
}

/* A page's links wait this long for robots.txt files when -T is 0. */
#define HTS_ROBOTS_WAIT_DEFAULT_S 120
/* Past that, a new host still gets this long, so a hung one cannot hide it. */
#define HTS_ROBOTS_GRACE_MS 1000

/* Read the pending robots.txt of adr now. The links of page ptr share one -T
   of waiting, and each host gets at least HTS_ROBOTS_GRACE_MS of it. */
static void robots_txt_read_now(httrackp *opt, struct_back *sback,
                                cache_back *cache, int ptr, const char *adr) {
  robots_wizard *const robots = (robots_wizard *) opt->robotsptr;
  const TStamp budget_ms =
      (TStamp) (opt->timeout > 0 ? opt->timeout : HTS_ROBOTS_WAIT_DEFAULT_S) *
      1000;
  const hts_mono start = hts_mono_now();
  TStamp allow_ms, waited_ms;

  if (robots->wait_page != ptr) {
    robots->wait_page = ptr;
    robots->wait_ms = 0;
  }
  allow_ms = hts_max_i64(budget_ms - robots->wait_ms,
                         hts_min_i64(budget_ms, HTS_ROBOTS_GRACE_MS));
  robots_txt_fetch_now(opt, sback, cache, ptr, adr,
                       hts_mono_add_ms(start, allow_ms));
  waited_ms = hts_mono_diff_ms(hts_mono_now(), start);
  robots->wait_ms += waited_ms;
  if (robots_awaitable(robots, adr)) {
    robots_waited_out(robots, adr);
    hts_log_print(opt, LOG_INFO,
                  "Following links to %s before its robots.txt, which did not "
                  "answer in %d ms",
                  adr_nologin(opt, adr), (int) waited_ms);
  }
}

hts_boolean hts_robots_unread_forbids(httrackp *opt, struct_back *sback,
                                      cache_back *cache, int ptr,
                                      int numero_passe, const char *adr,
                                      const char *fil) {
  robots_wizard *const robots = (robots_wizard *) opt->robotsptr;
  int jok;

  /* page 0 lists the seeds, which are fetched before their robots.txt */
  if (!opt->robots || robots == NULL || ptr <= 0 ||
      hts_starts_with_ci(adr, "ftp://") || hts_starts_with_ci(adr, "file://"))
    return HTS_FALSE;
  if (checkrobots(robots, adr, "") != -1) {
    /* no robots.txt is queued for a lone file */
    if (ishtml(opt, fil) == 0 ||
        !hts_record_robots_txt(opt, adr, fil, ptr, numero_passe, NULL, NULL))
      return HTS_FALSE;
  }
  if (!robots_awaitable(robots, adr))
    return HTS_FALSE;
  robots_txt_read_now(opt, sback, cache, ptr, adr);
  jok = filters_match_url(*opt->filters.filters, *opt->filters.filptr, adr, fil,
                          NULL);
  if (!hts_robots_forbids(opt, adr, fil, jok != 0 ? HTS_TRUE : HTS_FALSE,
                          jok == -1 ? HTS_TRUE : HTS_FALSE))
    return HTS_FALSE;
  /* check_link overrides robots.txt here as it does in hts_acceptlink */
  return RUN_CALLBACK3(opt, check_link, adr, fil, 1) != 0;
}

hts_boolean hts_robots_refuse_unread(httrackp *opt, struct_back *sback,
                                     cache_back *cache, int ptr,
                                     int numero_passe, const char *adr,
                                     const char *fil) {
  if (!hts_robots_unread_forbids(opt, sback, cache, ptr, numero_passe, adr,
                                 fil))
    return HTS_FALSE;
  hts_log_print(opt, LOG_DEBUG, "(robots.txt) forbidden link: %s%s",
                adr_nologin(opt, adr), fil);
  hts_link_refused(opt, ptr, adr, fil, HTS_REFUSAL_ROBOTS, NULL);
  return HTS_TRUE;
}

/* Like back_pluggable_sockets_strict, but leaves room for naming tests. */
static int back_pluggable_sockets(struct_back *sback, httrackp *opt) {
  int n;

  // ajouter autant de socket qu'on peut ajouter
  n = back_pluggable_sockets_strict(sback, opt);

  // vérifier qu'il restera assez de place pour les tests ensuite (en théorie, 1 entrée libre restante suffirait)
  n = hts_min_int(n, back_available(sback) - 8);

  // no space left on backing stack - do not back anymore
  if (back_available(sback) <= 2)
    n = 0;

  return n;
}

static void back_fill(struct_back *sback, httrackp *opt, cache_back *cache,
                      int ptr, int numero_passe) {
  int n = back_pluggable_sockets(sback, opt);

  if (opt->savename_delayed == HTS_SAVENAME_DELAYED_HARD &&
      !opt->delayed_cached) /* cancel (always delayed) */
    return;
  if (n > 0) {
    int p;

    if (ptr < cache->ptr_last) {        /* restart (2 scans: first html, then non html) */
      cache->ptr_ant = 0;
    }

    p = ptr + 1;
    /* on a déja parcouru */
    if (p < cache->ptr_ant)
      p = cache->ptr_ant;
    while (p < opt->lien_tot && n > 0 && back_checkmirror(opt)) {
      int ok = 1;

      // on ne met pas le fichier en backing si il doit être traité après ou s'il a déja été traité
      if (heap_at(opt, p)->pass2) { // 2è passe
        if (numero_passe != 1)
          ok = 0;
      } else {
        if (numero_passe != 0)
          ok = 0;
      }

      if (heap_at(opt, p)->sav == NULL || heap_at(opt, p)->sav[0] == '\0' ||
          !hts_savename_claimed(opt, heap_at(opt, p)->sav)) {
        ok = 0;
      }
      // note: si un backing est fini, il reste en mémoire jusqu'à ce que
      // le ptr l'atteigne
      if (ok) {
        if (!back_exist(sback, opt, heap_at(opt, p)->adr, heap_at(opt, p)->fil,
                        heap_at(opt, p)->sav)) {
          if (back_add(sback, opt, cache, heap_at(opt, p)->adr,
                       heap_at(opt, p)->fil, heap_at(opt, p)->sav,
                       heap_at(opt, heap_at(opt, p)->precedent)->adr,
                       heap_at(opt, heap_at(opt, p)->precedent)->fil,
                       heap_at(opt, p)->testmode,
                       heap_at(opt, p)->refetch_whole,
                       heap_at(opt, p)->disk_copy_foreign,
                       &heap_at(opt, p)->fetch) == -1) {
            hts_log_print(opt, LOG_DEBUG,
                          "error: unable to add more links through back_add "
                          "for back_fill");
            n = 0;              // sortir
          } else {
            n--;
          }
        }
      }
      p++;
    } // while
    /* sauver position dernière anticipation */
    cache->ptr_ant = p;
    cache->ptr_last = ptr;
  }
}

// ---

// Poll stdin.. si besoin
#if HTS_POLL
#ifdef _WIN32
int check_stdin(void) {
  /* Read the console queue, because stdin's EOF would read as a keystroke. */
  return (_kbhit());
}
#else
static int check_flot(T_SOC s) {
  fd_set fds;
  struct timeval tv;

  if (!hts_soc_selectable(s))
    return 0;
  FD_ZERO(&fds);
  FD_SET((T_SOC) s, &fds);
  tv.tv_sec = 0;
  tv.tv_usec = 0;
  select(s + 1, &fds, NULL, NULL, &tv);
  return FD_ISSET(s, &fds);
}
int check_stdin(void) {
  int c;

  fflush(stdout);
  if (!check_flot(0))
    return 0;
  /* An stdin at EOF stays readable and reads as a keypress (#1072). Clear EOF
     because a terminal can get input again after a ^D. */
  clearerr(stdin);
  if ((c = fgetc(stdin)) == EOF)
    return 0;
  ungetc(c, stdin);
  return 1;
}
#endif
#endif

int check_sockerror(T_SOC s) {
  fd_set fds;
  struct timeval tv;

  if (!hts_soc_selectable(s))
    return 1;
  FD_ZERO(&fds);
  FD_SET((T_SOC) s, &fds);
  tv.tv_sec = 0;
  tv.tv_usec = 0;
  select((int) s + 1, NULL, NULL, &fds, &tv);
  return FD_ISSET(s, &fds);
}

// Attente de touche
int ask_continue(httrackp * opt) {
  const char *s = RUN_CALLBACK1(opt, query2, opt->state.HTbuff);
  int go = 1;

  if (s != NULL && strnotempty(s) &&
      (hts_streq_ci(s, "N") || hts_streq_ci(s, "NO") || hts_streq_ci(s, "NON")))
    go = 0;
  if (HAS_CALLBACK(opt, query2)) /* nobody was asked otherwise */
    hts_log_print(opt, LOG_NOTICE, "(wizard) answer '%s' to \"%.*s\": %s",
                  s != NULL ? s : "", (int) strcspn(opt->state.HTbuff, "\r\n"),
                  opt->state.HTbuff, go ? "continue" : "abort");
  return go;
}

// nombre de digits dans un nombre
int nombre_digit(int n) {
  int i = 1;

  while(n >= 10) {
    n /= 10;
    i++;
  }
  return i;
}

static int hts_cancel_file_push_(httrackp * opt, const char *url) {
  if (url != NULL && url[0] != '\0') {
    htsoptstatecancel **cancel;
    htsoptstatecancel *node;
    char *copy;

    /* search for available place to store a new htsoptstatecancel* */
    for(cancel = &opt->state.cancel; *cancel != NULL;
        cancel = &((*cancel)->next)) {
      if (strcmp((*cancel)->url, url) == 0) {
        return 1;               /* already there */
      }
    }
    node = malloct(sizeof(*node));
    copy = strdupt(url);
    if (node == NULL || copy == NULL) {
      freet(node);
      freet(copy);
      return 1;
    }
    node->next = NULL;
    node->url = copy;
    *cancel = node;
    return 0;
  }
  return 1;
}

/* cancel a file (locked) */
HTSEXT_API int hts_cancel_file_push(httrackp * opt, const char *url) {
  int ret;

  hts_mutexlock(&opt->state.lock);
  ret = hts_cancel_file_push_(opt, url);
  hts_mutexrelease(&opt->state.lock);
  return ret;
}

static char *hts_cancel_file_pop_(httrackp * opt) {
  if (opt->state.cancel != NULL) {
    htsoptstatecancel **cancel;
    htsoptstatecancel *ret;
    char *url;

    for(cancel = &opt->state.cancel; (*cancel)->next != NULL;
        cancel = &((*cancel)->next)) ;
    ret = *cancel;
    *cancel = NULL;
    /* the string goes to the caller, the node does not outlive the pop */
    url = ret->url;
    freet(ret);
    return url;
  }
  return NULL;                  /* no entry */
}

char *hts_cancel_file_pop(httrackp * opt) {
  char *ret;

  hts_mutexlock(&opt->state.lock);
  ret = hts_cancel_file_pop_(opt);
  hts_mutexrelease(&opt->state.lock);
  return ret;
}

hts_boolean hts_take_skip(httrackp *opt) {
  if (!opt->state._hts_cancel)
    return HTS_FALSE;
  if (!hts_engine_of(opt)->in_htsparse)
    opt->state._hts_cancel = 0;
  return HTS_TRUE;
}

void hts_skip_begin(httrackp *opt) { (void) !hts_take_skip(opt); }

HTSEXT_API void hts_cancel_test(httrackp * opt) {
  if (opt->state._hts_in_html_parsing == 2)
    opt->state._hts_cancel = 2;
}
HTSEXT_API void hts_cancel_parsing(httrackp * opt) {
  if (opt->state._hts_in_html_parsing)
    opt->state._hts_cancel = 1;
}

// en train de parser un fichier html? réponse: % effectués
// flag>0 : refresh demandé
HTSEXT_API int hts_is_parsing(httrackp * opt, int flag) {
  if (opt->state._hts_in_html_parsing) {        // parsing?
    if (flag >= 0)
      opt->state._hts_in_html_poll = 1; // faudrait un tit refresh
    return hts_max_int(opt->state._hts_in_html_done, 1); // % effectués
  } else {
    return 0;                   // non
  }
}

HTSEXT_API int hts_is_testing(httrackp *opt) {
  /* engine phases 2..6 report 1..5, named in httrack-library.h */
  const int phase = opt->state._hts_in_html_parsing;

  return phase >= 2 && phase <= 6 ? phase - 1 : 0;
}
HTSEXT_API int hts_is_exiting(httrackp * opt) {
  return hts_load_acquire_int(&opt->state.exit_xh);
}

hts_boolean hts_run_is_ending(httrackp *opt) {
  return hts_is_exiting(opt) || hts_load_acquire_int(&opt->state.stop);
}

HTSEXT_API hts_boolean hts_stop_requested(httrackp *opt) {
  return opt != NULL && hts_run_is_ending(opt);
}

HTSEXT_API void hts_log_off(httrackp *opt) {
  if (opt != NULL) {
    opt->log = NULL;
    opt->errlog = NULL;
  }
}

// message d'erreur?
char *hts_errmsg(httrackp * opt) {
  hts_hide_secrets(opt, opt->state._hts_errmsg, sizeof(opt->state._hts_errmsg));
  return opt->state._hts_errmsg;
}

// mode pause transfer
HTSEXT_API int hts_setpause(httrackp * opt, int p) {
  /* Atomic, so back_wait_challenge() sees every write. Its mark reads 1. */
  if (p >= 0)
    hts_store_release_int(&opt->state._hts_setpause, p != 0 ? 1 : 0);
  return hts_is_paused(opt) ? 1 : 0;
}

// ask for termination
HTSEXT_API int hts_request_stop(httrackp *opt, hts_boolean keep_resume) {
  if (opt != NULL) {
    int cur;
    int next;

    hts_log_print(opt, LOG_ERROR, "Exit requested by shell or user");
    hts_mutexlock(&opt->state.lock);
    /* a cap's stop is not the user's, so only a user's second call cuts */
    do {
      cur = hts_load_acquire_int(&opt->state.stop);
      next = cur >= HTS_STOP_FINISH ? HTS_STOP_CUT : HTS_STOP_FINISH;
    } while (cur < next && !hts_cas_int(&opt->state.stop, cur, next));
    /* 1, as SIGTERM writes, spares hts-cache/ref for a later --continue */
    if (keep_resume)
      hts_note_stop(&opt->state.exit_xh);
    hts_mutexrelease(&opt->state.lock);
  }
  return 0;
}

HTSEXT_API hts_boolean hts_has_stopped(httrackp *opt) {
  int ended;
  hts_mutexlock(&opt->state.lock);
  ended = opt->state.is_ended;
  hts_mutexrelease(&opt->state.lock);
  return ended;
}

HTSEXT_API hts_boolean hts_wait_stopped(httrackp *opt, int timeout_ms) {
  const hts_mono start = hts_mono_now();

  if (opt == NULL)
    return HTS_TRUE;
  for (;;) {
    const hts_mono now = hts_mono_now();

    /* Backstop: hts_main2() stops the FTP workers before it sets is_ended. */
    if (hts_has_stopped(opt) && !ftp_workers_hold(opt))
      return HTS_TRUE;
    if (timeout_ms >= 0 && hts_mono_diff_ms(now, start) >= timeout_ms)
      return HTS_FALSE;
    Sleep(10);
  }
}

HTSEXT_API hts_tristate hts_mirror_completed(httrackp *opt) {
  hts_tristate completed;
  hts_mutexlock(&opt->state.lock);
  completed = opt->mirror_completed;
  hts_mutexrelease(&opt->state.lock);
  return completed;
}

// URLs injected into a running mirror
void hts_addurl_free(char **url) {
  if (url != NULL) {
    size_t i;

    for (i = 0; url[i] != NULL; i++) {
      freet(url[i]);
    }
    freet(url);
  }
}

/* Install url and return what it replaced (locked) */
static char **hts_addurl_swap_(httrackp *opt, char **url) {
  char **const old = opt->state._hts_addurl;

  opt->state._hts_addurl = url;
  return old;
}

char **hts_addurl_take(httrackp *opt) {
  char **old;

  hts_mutexlock(&opt->state.lock);
  old = hts_addurl_swap_(opt, NULL);
  hts_mutexrelease(&opt->state.lock);
  return old;
}

/* Deep copy: the caller's array is typically a stack local, and the engine
   thread reads the list long after the call returns. */
HTSEXT_API hts_boolean hts_addurl(httrackp *opt, char **url) {
  char **copy = NULL;
  size_t n = 0, i;
  hts_boolean ok;

  if (url != NULL) {
    for (n = 0; url[n] != NULL; n++)
      ;
  }
  /* An empty list adds nothing, like NULL. */
  if (n != 0) {
    copy = (char **) calloct(n + 1, sizeof(char *));
    for (i = 0; copy != NULL && i < n; i++) {
      if ((copy[i] = strdupt(url[i])) == NULL) {
        hts_addurl_free(copy);
        return HTS_FALSE;
      }
    }
    if (copy == NULL)
      return HTS_FALSE;
  }
  /* One critical section, so two racing callers both land in the list. */
  hts_mutexlock(&opt->state.lock);
  if (copy != NULL) {
    char **const old = opt->state._hts_addurl;
    size_t n_old = 0;
    char **list;

    while (old != NULL && old[n_old] != NULL)
      n_old++;
    list = n <= SIZE_MAX / sizeof(char *) - 1 - n_old
               ? (char **) realloct(old, (n_old + n + 1) * sizeof(char *))
               : NULL;
    if (list != NULL) {
      memcpy(list + n_old, copy, (n + 1) * sizeof(char *));
      opt->state._hts_addurl = list;
      freet(copy); /* the strings now belong to list */
    }
    ok = list != NULL;
  } else {
    ok = opt->state._hts_addurl != NULL;
  }
  hts_mutexrelease(&opt->state.lock);
  if (!ok)
    hts_addurl_free(copy);
  return ok;
}

HTSEXT_API hts_boolean hts_resetaddurl(httrackp *opt) {
  hts_addurl_free(hts_addurl_take(opt));
  return HTS_FALSE;
}

char **hts_addfilter_take(httrackp *opt) {
  char **old;

  hts_mutexlock(&opt->state.lock);
  old = opt->live_filters;
  opt->live_filters = NULL;
  hts_mutexrelease(&opt->state.lock);
  return old;
}

/* Writes rule, decoded, to norm (HTS_FILTER_MAXLEN + 1 bytes). Returns
   HTS_FALSE if the rule is refused. */
static hts_boolean filter_rule_normalize_(const char *rule, char *norm) {
  size_t i;

  if (rule == NULL || (rule[0] != '+' && rule[0] != '-') || rule[1] == '\0')
    return HTS_FALSE;
  for (i = 0; rule[i] != '\0'; i++) {
    if ((unsigned char) rule[i] < ' ')
      return HTS_FALSE;
  }
  return filter_rule_decode_(rule, hts_buf_at(norm, HTS_FILTER_MAXLEN + 1));
}

char *hts_filter_rule_copy(const char *rule) {
  char BIGSTK norm[HTS_FILTER_MAXLEN + 1];

  return filter_rule_normalize_(rule, norm) ? strdupt(norm) : NULL;
}

HTSEXT_API hts_boolean hts_filter_rule_ok(const char *rule) {
  char BIGSTK norm[HTS_FILTER_MAXLEN + 1];

  return filter_rule_normalize_(rule, norm);
}

char **hts_setfilters_take(httrackp *opt) {
  char **old;

  hts_mutexlock(&opt->state.lock);
  old = opt->live_filters_set;
  opt->live_filters_set = NULL;
  hts_mutexrelease(&opt->state.lock);
  return old;
}

HTSEXT_API hts_boolean hts_setfilters(httrackp *opt, const char *const *rules) {
  char **copy, **old_set, **old_adds;
  size_t n, i;

  if (opt == NULL || rules == NULL)
    return HTS_FALSE;
  n = 0;
  while (rules[n] != NULL)
    n++;
  if ((copy = (char **) calloct(n + 1, sizeof(char *))) == NULL)
    return HTS_FALSE;
  for (i = 0; i < n; i++) {
    if ((copy[i] = hts_filter_rule_copy(rules[i])) == NULL) {
      hts_addurl_free(copy);
      return HTS_FALSE;
    }
  }
  /* the new list supersedes rules added before it */
  hts_mutexlock(&opt->state.lock);
  old_set = opt->live_filters_set;
  old_adds = opt->live_filters;
  opt->live_filters_set = copy;
  opt->live_filters = NULL;
  hts_mutexrelease(&opt->state.lock);
  hts_addurl_free(old_set);
  hts_addurl_free(old_adds);
  return HTS_TRUE;
}

HTSEXT_API hts_boolean hts_addfilter(httrackp *opt, const char *rule) {
  char *copy;
  char **list;
  size_t n = 0;

  if (opt == NULL || (copy = hts_filter_rule_copy(rule)) == NULL)
    return HTS_FALSE;
  hts_mutexlock(&opt->state.lock);
  while (opt->live_filters != NULL && opt->live_filters[n] != NULL)
    n++;
  list = (char **) realloct(opt->live_filters, (n + 2) * sizeof(char *));
  if (list != NULL) {
    list[n] = copy;
    list[n + 1] = NULL;
    opt->live_filters = list;
  }
  hts_mutexrelease(&opt->state.lock);
  if (list == NULL) {
    freet(copy);
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

hts_security_capped hts_security_caps_apply(httrackp *opt) {
  hts_security_capped capped = {HTS_FALSE, HTS_FALSE, HTS_FALSE};

  if (opt->bypass_limits)
    return capped;
  if (opt->maxsoc <= 0 || opt->maxsoc > HTS_SECURITY_MAXSOC) {
    opt->maxsoc = HTS_SECURITY_MAXSOC;
    capped.maxsoc = HTS_TRUE;
  }
  if (opt->maxrate <= 0 || opt->maxrate > HTS_SECURITY_MAXRATE) {
    opt->maxrate = HTS_SECURITY_MAXRATE;
    capped.maxrate = HTS_TRUE;
  }
  if (opt->maxconn <= 0 || opt->maxconn > HTS_SECURITY_MAXCONN) {
    opt->maxconn = HTS_SECURITY_MAXCONN;
    capped.maxconn = HTS_TRUE;
  }
  return capped;
}

void hts_security_caps_log(httrackp *opt, hts_security_capped capped) {
  if (capped.maxsoc)
    hts_log_print(opt, LOG_WARNING,
                  "* security warning: maximum number of simultaneous "
                  "connections limited to %d to avoid server overload",
                  HTS_SECURITY_MAXSOC);
  if (capped.maxrate)
    hts_log_print(opt, LOG_WARNING,
                  "* security warning: maximum bandwidth limited to %d to "
                  "avoid server overload",
                  HTS_SECURITY_MAXRATE);
  if (capped.maxconn)
    hts_log_print(opt, LOG_WARNING,
                  "* security warning: maximum number of connections per "
                  "second limited to %d to avoid server overload",
                  (int) HTS_SECURITY_MAXCONN);
}

enum { CAP_MAXSOC = 1, CAP_MAXRATE = 2, CAP_MAXCONN = 4 };

void hts_security_caps_defer(httrackp *opt, hts_security_capped capped) {
  opt->caps_pending |= (capped.maxsoc ? CAP_MAXSOC : 0) |
                       (capped.maxrate ? CAP_MAXRATE : 0) |
                       (capped.maxconn ? CAP_MAXCONN : 0);
}

void hts_security_caps_flush(httrackp *opt) {
  hts_security_capped capped;
  int bits;

  hts_mutexlock(&opt->state.lock);
  bits = opt->caps_pending;
  opt->caps_pending = 0;
  hts_mutexrelease(&opt->state.lock);
  capped.maxsoc = (bits & CAP_MAXSOC) != 0;
  capped.maxrate = (bits & CAP_MAXRATE) != 0;
  capped.maxconn = (bits & CAP_MAXCONN) != 0;
  hts_security_caps_log(opt, capped);
}

/* Copy the options a front end changed, then apply the anti-abuse caps. */
HTSEXT_API int copy_htsopt(const httrackp * from, httrackp * to) {
  /* the engine reads the strings below under this lock */
  hts_mutexlock(&to->state.lock);
  if (from->maxsite > -1)
    to->maxsite = from->maxsite;

  if (from->maxfile_nonhtml > -1)
    to->maxfile_nonhtml = from->maxfile_nonhtml;

  if (from->maxfile_html > -1)
    to->maxfile_html = from->maxfile_html;

  if (from->maxsoc > 0)
    to->maxsoc = from->maxsoc;

  /* hts_tristate fields use HTS_DEFAULT (-1) for "unspecified": copy_htsopt
     skips them so the target keeps its value. */
  if (from->nearlink > -1)
    to->nearlink = from->nearlink;

  if (from->timeout > -1)
    to->timeout = from->timeout;

  if (from->rateout > -1)
    to->rateout = from->rateout;

  if (from->maxtime > -1)
    to->maxtime = from->maxtime;

  if (from->maxrate > -1)
    to->maxrate = from->maxrate;

  if (from->maxconn > 0)
    to->maxconn = from->maxconn;
  /* A fresh opt holds the default, so only another value is an edit. */
  if (from->max_retry_after >= 0 &&
      from->max_retry_after != HTS_DEFAULT_MAX_RETRY_AFTER)
    to->max_retry_after = from->max_retry_after;

  if (from->mptcp > -1)
    to->mptcp = from->mptcp;

  if (from->browser_headers > -1)
    to->browser_headers = from->browser_headers;

  /* The link table keys on it, so it cannot change under a running mirror. */
  if (from->check_cert > -1 && to->hash == NULL)
    to->check_cert = from->check_cert;
  if (from->sandbox != HTS_SANDBOX_MODE_UNSET)
    to->sandbox = from->sandbox;

  if (StringNotEmpty(from->user_agent))
    StringCopyS(to->user_agent, from->user_agent);

  if (StringNotEmpty(from->strip_query))
    StringCopyS(to->strip_query, from->strip_query);

  if (StringNotEmpty(from->host_alias))
    StringCopyS(to->host_alias, from->host_alias);
  if (StringNotEmpty(from->sandbox_read))
    StringCopyS(to->sandbox_read, from->sandbox_read);

  if (StringNotEmpty(from->accept_kinds))
    StringCopyS(to->accept_kinds, from->accept_kinds);

  /* An explicit -%a or -%l travels with its flag, so it stays explicit. */
  if (from->accept_given) {
    StringCopyS(to->accept, from->accept);
    to->accept_given = HTS_TRUE;
  }
  if (from->lang_given) {
    StringCopyS(to->lang_iso, from->lang_iso);
    to->lang_given = HTS_TRUE;
  }

  if (StringNotEmpty(from->cookies_file))
    StringCopyS(to->cookies_file, from->cookies_file);

  if (StringNotEmpty(from->warc_file))
    StringCopyS(to->warc_file, from->warc_file);
  if (from->sitemap)
    to->sitemap = from->sitemap;
  if (from->exit_outcome)
    to->exit_outcome = from->exit_outcome;
  if (StringNotEmpty(from->sitemap_url))
    StringCopyS(to->sitemap_url, from->sitemap_url);

  if (from->pause_max_ms > 0) {
    to->pause_min_ms = from->pause_min_ms;
    to->pause_max_ms = from->pause_max_ms;
  }

  if (from->retry > -1)
    to->retry = from->retry;

  if (from->hostcontrol > -1)
    to->hostcontrol = from->hostcontrol;

  if (from->errpage > -1)
    to->errpage = from->errpage;

  if (from->parseall > -1)
    to->parseall = from->parseall;

  /* delete_old is left alone, because shipped front ends send it inverted. */

  if (from->external > -1)
    to->external = from->external;

  if (from->fragment > -1)
    to->fragment = from->fragment;

  // test all: bit 8 de travel
  if (from->travel > -1) {
    if (from->travel & HTS_TRAVEL_TEST_ALL)
      to->travel |= HTS_TRAVEL_TEST_ALL;
    else
      to->travel &= HTS_TRAVEL_SCOPE_MASK;
  }

  /* the engine thread logs it: the caller may not own the log */
  hts_security_caps_defer(to, hts_security_caps_apply(to));
  hts_mutexrelease(&to->state.lock);
  return 0;
}

//

/* External modules callback */
int htsAddLink(htsmoduleStruct * str, char *link) {
  if (link != NULL && str != NULL && link[0] != '\0') {
    httrackp *const opt = (httrackp *) str->opt;
    struct_back *const sback = (struct_back *) str->sback;
    cache_back *const cache = (cache_back *) str->cache;
    hash_struct *const hashptr = (hash_struct *) str->hashptr;
    const int numero_passe = str->numero_passe;
    const int ptr = *str->ptr_;
    lien_adrfilsave afs;
    char BIGSTK codebase[HTS_URLMAXSIZE * 2];

    /* */
    int pass_fix, prio_fix;

    /* */
    int forbidden_url = 1;

    codebase[0] = '\0';

    hts_log_print(opt, LOG_DEBUG, "(module): adding link : '%s'",
                  url_nologin(opt, link));
    // recopie de "creer le lien"
    //    

    if (!RUN_CALLBACK1(opt, linkdetected, link)) {
      hts_log_print(opt, LOG_ERROR, "Link %s refused by external wrapper",
                    url_nologin(opt, link));
      return 0;
    }
    if (!RUN_CALLBACK2(opt, linkdetected2, link, NULL)) {
      hts_log_print(opt, LOG_ERROR, "Link %s refused by external wrapper(2)",
                    url_nologin(opt, link));
      return 0;
    }
    // adr = c'est la même
    // fil et save: save2 et fil2
    prio_fix = hts_max_int(heap_at(opt, ptr)->depth - 1, 0);
    pass_fix = hts_max_int(heap_at(opt, ptr)->pass2, numero_passe);
    if (heap_at(opt, ptr)->cod)
      strcpybuff(codebase, heap_at(opt, ptr)->cod); // codebase valable pour tt
                                                    // les classes descendantes
    if (strnotempty(codebase) == 0) {   // pas de codebase, construire
      char *a;

      if (str->relativeToHtmlLink == 0)
        strcpybuff(codebase, heap_at(opt, ptr)->fil);
      else
        strcpybuff(codebase, heap_at(opt, heap_at(opt, ptr)->precedent)->fil);
      a = hts_lastcharptr(codebase);
      while((*a) && (*a != '/') && (a > codebase))
        a--;
      if (*a == '/')
        *(a + 1) = '\0';        // cut
    } else {
      // keep only the path of an absolute codebase
      const char *host = codebase;

      if (hts_skip_prefix_ci(&host, "http://") ||
          hts_skip_prefix_ci(&host, "https://")) {
        char BIGSTK tempo[HTS_URLMAXSIZE * 2];
        char *a = strchr(host, '/');

        if (a) {
          strcpybuff(tempo, a);
          strcpybuff(codebase, tempo);  // couper host
        } else {
          hts_log_print(opt, LOG_ERROR, "Unexpected strstr error in base %s",
                        url_nologin(opt, codebase));
        }
      }
    }

    if (strlen(codebase) >= HTS_URLMAXSIZE) {
      hts_log_print(opt, LOG_ERROR, "Codebase too long, parsing skipped (%s)",
                    url_nologin(opt, codebase));
      return 0;
    }

    {
      char *lien = link;
      int dejafait = 0;

      if (strnotempty(lien) && strlen(lien) < HTS_URLMAXSIZE) {

        // calculer les chemins et noms de sauvegarde
        if (ident_url_relatif(lien, heap_adr(opt, ptr), codebase, &afs.af) >=
            0) { // reformage selon chemin
          int r;
          int set_prio_to = 0;
          int just_test_it = 0;

          forbidden_url =
              hts_acceptlink(opt, ptr, afs.af.adr, afs.af.fil, NULL, NULL,
                             HTS_FALSE, &set_prio_to, &just_test_it);
          hts_log_print(opt, LOG_DEBUG,
                        "result for wizard external module link: %d",
                        forbidden_url);

          /* Link accepted */
          if (!forbidden_url) {
            char BIGSTK tempo[HTS_URLMAXSIZE * 2];
            int a, b;

            tempo[0] = '\0';
            a = opt->savename_type;
            b = opt->savename_83;
            opt->savename_type = 0;
            opt->savename_83 = HTS_SAVENAME_83_LONG;
            // note: adr,fil peuvent être patchés
            hts_skip_begin(opt);
            r =
              url_savename(&afs, NULL, NULL, NULL, opt, sback, cache, hashptr, ptr, numero_passe,
                           NULL);
            // resolve unresolved type
            if (r != -1 && forbidden_url == 0 && IS_DELAYED_EXT(afs.save)
              ) {               // pas d'erreur, on continue
              lien_adrfil former;

              former.adr[0] = former.fil[0] = '\0';
              r = hts_wait_delayed(str, &afs, NULL, NULL, &former,
                                   &forbidden_url, NULL, NULL);
            }
            // end resolve unresolved type
            opt->savename_type = a;
            opt->savename_83 = b;
            if (r != -1 && !forbidden_url) {
              if (heap_sav(opt, ptr)) {
                if (lienrelatif(HTS_BUF(tempo), afs.save, heap_sav(opt, ptr)) ==
                    0) {
                  hts_log_print(
                      opt, LOG_DEBUG,
                      "(module): relative link at %s build with %s and %s: %s",
                      adr_nologin(opt, afs.af.adr), afs.save,
                      heap_sav(opt, ptr), tempo);
                  if (str->localLink
                      && str->localLinkSize > (int) strlen(tempo) + 1) {
                    strlcpybuff(str->localLink, tempo, str->localLinkSize);
                  }
                }
              }
            }
          }

          if (forbidden_url) {
            hts_log_print(opt, LOG_DEBUG, "(module): file not caught: %s",
                          url_nologin(opt, lien));
            if (str->localLink
                && str->localLinkSize > (int) (strlen(afs.af.adr) + strlen(afs.af.fil) + 8)) {
              /* It fits: the size is checked above. */
              (void) !hts_url_absolute(
                  hts_buf_at(str->localLink, (size_t) str->localLinkSize),
                  afs.af.adr, afs.af.fil);
            }
            r = -1;
          }
          //
          if (r != -1) {
            hts_log_print(opt, LOG_DEBUG, "(module): %s%s -> %s (base %s)",
                          adr_nologin(opt, afs.af.adr), afs.af.fil, afs.save,
                          url_nologin(opt, codebase));

            // modifié par rapport à l'autre version (cf prio_fix notamment et save2)

            // vérifier que le lien n'a pas déja été noté
            // si c'est le cas, alors il faut s'assurer que la priorité associée
            // au fichier est la plus grande des deux priorités
            //
            // On part de la fin et on essaye de se presser (économise temps machine)
            {
              int i = hash_read(hashptr, afs.save, NULL, HASH_STRUCT_FILENAME );    // lecture type 0 (sav)

              if (i >= 0) {
                heap_at(opt, i)->depth =
                    hts_max_int(heap_at(opt, i)->depth, prio_fix);
                dejafait = 1;
              }
            }

            if (!dejafait) {
              //
              // >>>> CREER LE LIEN JAVA <<<<

              // enregistrer fichier (MACRO)
              if (!hts_record_link(opt, afs.af.adr, afs.af.fil, afs.save, "", "", "")) {    // erreur, pas de place réservée
                /* fatal error -> exit */
                hts_store_release_int(&opt->state.exit_xh, -1);
                return 0;
              }
              // mode test?
              heap_top(opt)->testmode = 0;    // pas mode test
              heap_top(opt)->link_import = 0; // pas mode import

              // écrire autres paramètres de la structure-lien
              heap_top(opt)->premier = heap_at(opt, ptr)->premier;

              heap_top(opt)->precedent = ptr;
              // noter la priorité
              if (!set_prio_to)
                heap_top(opt)->depth = prio_fix;
              else
                /* lowest priority (catch page) */
                heap_top(opt)->depth =
                    hts_max_int(0, hts_min_int(heap_at(opt, ptr)->depth - 1,
                                               set_prio_to - 1));
              heap_top(opt)->pass2 = hts_max_int(pass_fix, numero_passe);
              heap_top(opt)->retry = opt->retry;

              hts_log_print(opt, LOG_DEBUG, "(module): OK, NOTE: %s%s -> %s",
                            adr_nologin(opt, heap_top(opt)->adr),
                            heap_top(opt)->fil, heap_top(opt)->sav);
            }
          }
        }
      }
    }

    return (forbidden_url == 0);
  }
  return 0;
}

// HTTrack Website Copier Copyright (C) 1998 Xavier Roche and other contributors
//
