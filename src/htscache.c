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
/*       cache system (index and stores files in cache)         */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htscache.h"

/* specific definitions */
#include "htscore.h"
#include "htsio.h"
#include "htsbasenet.h"
#include "htsmd5.h"
#include "htslines.h"
#include "htsckd.h"
#include <limits.h>
#include <time.h>

#include "htszlib.h"
#include "htscachecodec.h"
/* END specific definitions */

hts_boolean cache_url_key(hts_buf key, const char *adr, const char *fil) {
  if (hts_buf_try_cpy(key, adr) && hts_buf_try_cat(key, fil))
    return HTS_TRUE;
  if (key.size != 0)
    key.p[0] = '\0';
  return HTS_FALSE;
}

/* Zip cache backend. cache_init() refuses a pre-3.31 .dat/.ndx cache. */

void cache_mayadd(httrackp * opt, cache_back * cache, htsblk * r,
                  const char *url_adr, const char *url_fil,
                  const char *url_save) {
  hts_log_print(opt, LOG_DEBUG, "File checked by cache: %s",
                adr_nologin(opt, url_adr));
  // ---stockage en cache---
  // stocker dans le cache?
  if (opt->cache) {
    if (cache_writable(cache)) {
      // ensure not a temporary filename (should not happend ?!)
      if (IS_DELAYED_EXT(url_save)) {
        hts_log_print(
            opt, LOG_WARNING,
            "aborted cache validation: %s%s still has temporary name %s",
            adr_nologin(opt, url_adr), url_fil, url_save);
        return;
      }
      // Cache any answer, 404 and 301 included.
      if (statuscode_is_http(r->statuscode)) {
        if (!r->is_file) {
          // stocker fichiers (et robots.txt)
          if (url_save == NULL || (strnotempty(url_save))
              || (strcmp(url_fil, "/robots.txt") == 0)) {
            // ajouter le fichier au cache
            cache_add(opt, cache, r, url_adr, url_fil, url_save,
                      opt->all_in_cache, StringBuff(opt->path_html_utf8));
            //
            // store a reference NOT to redo the same test zillions of times!
            // (problem reported by Lars Clausen)
            // we just store statuscode + location (if any)
            const hts_buf key = OPT_GET_HTS_BUF(opt);

            if (url_save == NULL && r->statuscode / 100 >= 3 &&
                cache_url_key(key, url_adr, url_fil)) {
              // cached "fast" header doesn't yet exists
              if (coucal_read(cache->cached_tests, key.p, NULL) == 0) {
                /* a full-capacity location plus the status-code line */
                char BIGSTK tempo[HTS_LOCATION_SIZE + 32];

                hts_buf_printf_clip(HTS_BUF(tempo), "%d", (int) r->statuscode);
                if (r->location != NULL && r->location[0] != '\0') {
                  strcatbuff(tempo, "\n");
                  strcatbuff(tempo, r->location);
                }
                hts_log_print(
                    opt, LOG_DEBUG, "Cached fast-header response: %s%s is %d",
                    adr_nologin(opt, url_adr), url_fil, (int) r->statuscode);
                coucal_add(cache->cached_tests, key.p,
                           (intptr_t) strdupt(tempo));
              }
            }
          }
        }
      }
    }
  }
  // ---fin stockage en cache---
}

/* See htscache.h. */
void cache_forget_test(cache_back *cache, const char *adr, const char *fil) {
  char BIGSTK key[CACHE_KEY_SIZE];

  if (cache->cached_tests != NULL && cache_url_key(HTS_BUF(key), adr, fil))
    coucal_remove(cache->cached_tests, key);
}

/* Cache write failed: a fatal errno or a failure streak aborts the mirror
   (exit_xh); an isolated failure only drops the current entry. */
static void cache_zip_write_failed(httrackp *opt, cache_back *cache,
                                   const char *what, int zErr,
                                   hts_boolean entry_open, const char *url_adr,
                                   const char *url_fil) {
  const int fatal_errno = zErr == ZIP_ERRNO && check_fatal_io_errno();
  char errbuf[HTS_STRERROR_SIZE];

  /* Roll the partial member back: closing it would commit a short body under
     the X-Size already written into its local header. */
  if (entry_open && zipAbandonFileInZip((zipFile) cache->zipOutput) != ZIP_OK) {
    /* the bytes are still past the rewound position, and a tail longer than a
       reader's backscan hides the directory the close writes after it */
    hts_log_print(opt, LOG_WARNING,
                  "cache rollback incomplete, the cache file may not reopen");
  }
  cache->zipWriteFailures++;
  if (fatal_errno || cache->zipWriteFailures >= CACHE_MAX_WRITE_FAILURES) {
    if (!cache->zipWriteFailed) {
      cache->zipWriteFailed = HTS_TRUE;
      if (fatal_errno) {
        hts_log_print(opt, LOG_ERROR,
                      "Mirror aborted: disk full or filesystem problems");
      } else {
        hts_log_print(opt, LOG_ERROR,
                      "Mirror aborted: cache write failed (%s): %s", what,
                      hts_get_zerror(zErr, HTS_BUF(errbuf)));
      }
    }
    /* fatal: stop the mirror, exit non-zero */
    hts_store_release_int(&opt->state.exit_xh, -1);
  } else {
    hts_log_print(opt, LOG_WARNING,
                  "cache write failed (%s: %s), entry not cached: %s%s", what,
                  hts_get_zerror(zErr, HTS_BUF(errbuf)),
                  adr_nologin(opt, url_adr), url_fil);
  }
}

/* Fail r with "<what>: <message for err>", clipped to r->msg's 80 bytes. */
void cache_read_failed(htsblk *r, const char *what, int err) {
  char errbuf[HTS_STRERROR_SIZE];

  r->statuscode = STATUSCODE_INVALID;
  htsblk_failf(r, "%s: %s", what, hts_strerror(err, HTS_BUF(errbuf)));
}

/* Stream fp into the cache entry opened on zf. Returns Z_OK, the zip error,
   or CACHE_ZIP_READ_ERROR, which must abandon the truncated entry. */
int cache_zip_store_stream(zipFile zf, FILE *fp) {
  char BIGSTK buff[32768];
  size_t nl;

  do {
    int zErr;

    nl = fread(buff, 1, sizeof(buff), fp);
    if (nl > 0 && (zErr = zipWriteInFileInZip(zf, buff, (int) nl)) != Z_OK)
      return zErr;
  } while (nl == sizeof(buff)); // a short read is the end or an error
  return ferror(fp) ? CACHE_ZIP_READ_ERROR : Z_OK;
}

static void cache_add_ex(httrackp *opt, cache_back *cache, const htsblk *r,
                         const char *url_adr, const char *url_fil,
                         const char *url_save, int all_in_cache,
                         const char *path_prefix, hts_boolean kept);
static htsblk cache_readex_(httrackp *opt, cache_back *cache, const char *adr,
                            const char *fil, const char *save, hts_buf location,
                            hts_buf return_save, int readonly,
                            hts_boolean include_kept, hts_boolean *on_disk);

/* Is save copied whole into return_save? A clipped name would point at a file
 * we never stored, so a long one is refused. */
static hts_boolean cache_return_save(htsblk *r, hts_buf return_save,
                                     const char *save) {
  if (hts_buf_cpy_clip(return_save, save))
    return HTS_TRUE;
  return_save.p[0] = '\0';
  strcpybuff(r->msg, "Cache Read Error : Filename Too Long");
  return HTS_FALSE;
}

void cache_keep_previous(httrackp *opt, cache_back *cache, const char *url_adr,
                         const char *url_fil, const char *url_save) {
  char BIGSTK previous_save[HTS_URLMAXSIZE * 2];
  htsblk r;

  if (!opt->cache || !cache_writable(cache) || url_save == NULL ||
      !strnotempty(url_save) || IS_DELAYED_EXT(url_save))
    return;
  if (cache->kept != NULL) {
    const hts_buf key = OPT_GET_HTS_BUF(opt);

    if (cache_url_key(key, url_adr, url_fil)) {
      if (coucal_read(cache->kept, key.p, NULL) != 0)
        return; /* another attempt at the same link already stored it */
      coucal_add(cache->kept, key.p, 1);
    }
  }
  /* Headers only: a kept entry carries no body, so nothing is read from the
     previous cache or from disk, whatever the file's size. */
  previous_save[0] = '\0';
  r = cache_readex_(opt, cache, url_adr, url_fil, NULL, hts_buf_none(),
                    HTS_BUF(previous_save), 1, HTS_TRUE, NULL);
  /* The entry must name this very file: fexist() upstream proves only that
     something occupies the name, which a collision flip fills with another
     URL's file. */
  if (statuscode_is_http(r.statuscode) &&
      strcmp(previous_save, url_save) == 0) {
    hts_log_print(opt, LOG_DEBUG, "keeping the previous cache entry for %s%s",
                  adr_nologin(opt, url_adr), url_fil);
    /* an error entry may have written nothing under its name */
    if (HTTP_IS_OK(r.statuscode))
      hts_owned_note(opt, url_save, HTS_OWNED_EARLIER);
    cache_add_ex(opt, cache, &r, url_adr, url_fil, url_save, opt->all_in_cache,
                 StringBuff(opt->path_html_utf8), HTS_TRUE);
  }
}

/* Append the confining lines of the old cache's entry for adr fil. */
static int cache_put_old_confines(cache_back *cache, const char *adr,
                                  const char *fil, hts_buf headers,
                                  size_t *used, int *dropped, size_t reserve,
                                  unsigned skip) {
  char BIGSTK key[CACHE_KEY_SIZE];
  char BIGSTK block[CACHE_HEADERS_SIZE + 2];
  size_t keyLen = 0;
  intptr_t pos;
  int len, replaced;

  if (cache->zipInput == NULL || cache->hashtable == NULL ||
      !slcatprintfbuff(key, sizeof(key), &keyLen, "%s%s", adr, fil) ||
      !coucal_read(cache->hashtable, key, &pos) ||
      !hts_cache_seek_entry((unzFile) cache->zipInput, pos, key, NULL) ||
      unzOpenCurrentFile((unzFile) cache->zipInput) != Z_OK) {
    return 0;
  }
  len = unzGetLocalExtrafield((unzFile) cache->zipInput, block,
                              sizeof(block) - 2);
  replaced = len > 0 ? hts_cache_put_confines(headers, used, dropped, reserve,
                                              hts_span_at(block, (size_t) len),
                                              HTS_TRUE, skip)
                     : 0;
  (void) !unzCloseCurrentFile((unzFile) cache->zipInput); /* read-only */
  return replaced;
}

/* Store an entry. A kept one holds headers only (#1421). */
static void cache_add_ex(httrackp *opt, cache_back *cache, const htsblk *r,
                         const char *url_adr, const char *url_fil,
                         const char *url_save, int all_in_cache,
                         const char *path_prefix, hts_boolean kept) {
  char BIGSTK filename[CACHE_ENTRYNAME_SIZE];
  char catbuff[CATBUFF_SIZE];
  int dataincache = 0;          // put data in cache ?
  char BIGSTK headers[CACHE_HEADERS_SIZE];
  size_t headersSize = 0;
  int headersDropped = 0;
  size_t confinesReserve;
  int confinesReplaced;

  zip_fileinfo fi;
  const char *url_save_suffix = url_save;
  int zErr;

  /* already failed and aborting; don't touch the broken stream again */
  if (cache->zipWriteFailed)
    return;

  // robots.txt hack
  if (url_save == NULL) {
    dataincache = 0;            // testing links
  } else {
    if ((strnotempty(url_save) == 0)) {
      if (strcmp(url_fil, "/robots.txt") == 0)  // robots.txt
        dataincache = 1;
      else
        return;                 // error (except robots.txt)
    }

    /* Data in cache ? */
    if (is_hypertext_mime(opt, r->contenttype, url_fil)
        || (may_be_hypertext_mime(opt, r->contenttype, url_fil)
            && r->adr != NULL)
        /* store error messages! */
        || !HTTP_IS_OK(r->statuscode)
      ) {
      dataincache = 1;
    } else if (all_in_cache) {
      dataincache = 1;
    }
  }

  if (kept)
    dataincache = 0;

  if (r->size < 0)              // error
    return;

  // data in cache must fit the 32-bit zip API and load back in memory
  if (dataincache && !hts_inmem_size_fits(r->size)) {
    if (r->is_write && url_save != NULL && strnotempty(url_save)) {
      hts_log_print(opt, LOG_WARNING,
                    "file too large for the cache, storing headers only: %s%s",
                    adr_nologin(opt, url_adr), url_fil);
      dataincache = 0;
    } else {
      hts_log_print(opt, LOG_WARNING,
                    "entry too large for the cache, not cached: %s%s",
                    adr_nologin(opt, url_adr), url_fil);
      return;
    }
  }

  /* Fields */
  headers[0] = '\0';
  headersSize = 0;
  /* */
  if (!hts_cache_status_line(HTS_BUF(headers), &headersSize, r->statuscode,
                             r->msg)) {
    headersDropped++;
  }

  if (path_prefix != NULL && path_prefix[0] != '\0' && url_save != NULL
      && url_save[0] != '\0') {
    int prefixLen = (int) strlen(path_prefix);

    if (strncmp(url_save, path_prefix, prefixLen) == 0) {
      url_save_suffix += prefixLen;
    }
  }

  /* Second line MUST ALWAYS be X-In-Cache */
  ZIP_FIELD_INT_FORCE(headers, headersSize, headersDropped, "X-In-Cache",
                      dataincache);
  ZIP_FIELD_INT(headers, headersSize, headersDropped, "X-StatusCode",
                r->statuscode);
  ZIP_FIELD_INT(headers, headersSize, headersDropped, "X-Kept", kept ? 1 : 0);
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "X-StatusMessage",
                   r->msg);
  ZIP_FIELD_INT(headers, headersSize, headersDropped, "X-Size",
                r->size); // size
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "Content-Type",
                   r->contenttype); // contenttype
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "X-Charset",
                   r->charset); // contenttype
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "Last-Modified",
                   r->lastmodified); // last-modified
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "Etag",
                   r->etag); // Etag
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "Location",
                   r->location); // 'location' pour moved
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "Content-Disposition",
                   r->cdispo); // Content-disposition
  /* X-Save first of the three: the only one a reader acts on, so a full block
     must not drop it (X-Addr/X-Fil are pass-through metadata) */
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "X-Save",
                   url_save_suffix); // Original save filename
  confinesReserve = strlen(url_adr) + strlen(url_fil) + sizeof("X-Addr: \r\n") +
                    sizeof("X-Fil: \r\n");
  confinesReplaced = 0;
  if (r->headers != NULL) {
    confinesReplaced = hts_cache_put_confines(
        HTS_BUF(headers), &headersSize, &headersDropped, confinesReserve,
        hts_span_of(r->headers), HTS_FALSE, 0);
  }
  /* a 304 replaces only the stored types it carries (RFC 9111 4.3.4) */
  if (r->headers == NULL || r->notmodified) {
    confinesReplaced += cache_put_old_confines(
        cache, url_adr, url_fil, HTS_BUF(headers), &headersSize,
        &headersDropped, confinesReserve,
        r->headers != NULL
            ? hts_cache_confines_in(hts_span_of(r->headers), HTS_FALSE)
            : 0);
  }
  if (confinesReplaced != 0) {
    hts_log_print(opt, LOG_WARNING,
                  "%d confining header(s) cached as a stricter stand-in: %s%s",
                  confinesReplaced, adr_nologin(opt, url_adr), url_fil);
  }
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "X-Addr",
                   url_adr); // Original address
  ZIP_FIELD_STRING(headers, headersSize, headersDropped, "X-Fil",
                   url_fil); // Original URI filename
  if (headersDropped != 0) {
    hts_log_print(opt, LOG_WARNING,
                  "cached headers too large or holding a line break, %d "
                  "field(s) dropped: %s%s",
                  headersDropped, adr_nologin(opt, url_adr), url_fil);
  }

  /* Filename */
  {
    size_t used = 0;

    /* the URL comes off the wire: drop the entry rather than abort the mirror,
       and stop where the index load does so nothing written is unreadable */
    if (!slcatprintfbuff(filename, sizeof(filename) - 2, &used, "%s%s%s",
                         link_has_authority(url_adr) ? "" : "http://", url_adr,
                         url_fil)) {
      hts_log_print(opt, LOG_WARNING,
                    "URL too long to be cached, entry not cached: %s%s",
                    adr_nologin(opt, url_adr), url_fil);
      return;
    }
  }

  /* Time */
  hts_cache_zip_date(&fi, r->lastmodified);

  /* Open file - NOTE: headers in "comment" */
  if ((zErr = zipOpenNewFileInZip((zipFile) cache->zipOutput, filename, &fi,
                                  /* 
                                     Store headers in realtime in the local file directory as extra field
                                     In case of crash, we'll be able to recover the whole ZIP file by rescanning it
                                   */
                                  headers, (uInt) strlen(headers), NULL, 0, NULL,       /* comment */
                                  Z_DEFLATED, Z_DEFAULT_COMPRESSION)) != Z_OK) {
    cache_zip_write_failed(opt, cache, "opening a cache entry", zErr, HTS_FALSE,
                           url_adr, url_fil);
    return;
  }

  /* Write data in cache */
  if (dataincache) {
    if (r->is_write == 0) {
      const hts_span body = hts_blk_body(r);

      if (body.len > 0) {
        if ((zErr = zipWriteInFileInZip((zipFile) cache->zipOutput, body.p,
                                        (int) body.len)) != Z_OK) {
          cache_zip_write_failed(opt, cache, "writing to the cache", zErr,
                                 HTS_TRUE, url_adr, url_fil);
          return;
        }
      }
    } else {
      FILE *fp;

      // On recopie le fichier->.
      LLint file_size = fsize_utf8(fconv(catbuff, sizeof(catbuff), url_save));

      if (file_size >= 0) {
        fp = FOPEN(fconv(catbuff, sizeof(catbuff), url_save), "rb");
        if (fp != NULL) {
          zErr = cache_zip_store_stream((zipFile) cache->zipOutput, fp);
          if (zErr != Z_OK) {
            /* before fclose(): check_fatal_io_errno() reads the live errno */
            cache_zip_write_failed(
                opt, cache,
                zErr == CACHE_ZIP_READ_ERROR ? "reading a file into the cache"
                                             : "writing to the cache",
                zErr == CACHE_ZIP_READ_ERROR ? ZIP_ERRNO : zErr, HTS_TRUE,
                url_adr, url_fil);
            fclose(fp);
            return;
          }
          fclose(fp);
        } else {
          /* Err FIXME - lost file */
        }
      }                         /* Empty files are OK */
    }
  }

  /* Close */
  if ((zErr = zipCloseFileInZip((zipFile) cache->zipOutput)) != Z_OK) {
    cache_zip_write_failed(opt, cache, "closing a cache entry", zErr, HTS_FALSE,
                           url_adr, url_fil);
    return;
  }

  /* Flush */
  if ((zErr = zipFlush((zipFile) cache->zipOutput)) != 0) {
    cache_zip_write_failed(opt, cache, "flushing the cache", zErr, HTS_FALSE,
                           url_adr, url_fil);
    return;
  }

  cache->zipWriteFailures = 0; /* entry stored: reset the failure streak */
}

void cache_add(httrackp *opt, cache_back *cache, const htsblk *r,
               const char *url_adr, const char *url_fil, const char *url_save,
               int all_in_cache, const char *path_prefix) {
  cache_add_ex(opt, cache, r, url_adr, url_fil, url_save, all_in_cache,
               path_prefix, HTS_FALSE);
}

htsblk cache_read(httrackp *opt, cache_back *cache, const char *adr,
                  const char *fil, const char *save, hts_buf location) {
  return cache_readex(opt, cache, adr, fil, save, location, hts_buf_none(), 0);
}

htsblk cache_read_ro(httrackp *opt, cache_back *cache, const char *adr,
                     const char *fil, const char *save, hts_buf location) {
  return cache_readex(opt, cache, adr, fil, save, location, hts_buf_none(), 1);
}

htsblk cache_read_including_broken(httrackp *opt, cache_back *cache,
                                   const char *adr, const char *fil,
                                   hts_buf return_save,
                                   hts_buf return_location) {
  htsblk r;

  if (!hts_buf_is_none(return_save))
    return_save.p[0] = '\0';
  r = cache_readex_(opt, cache, adr, fil, NULL, return_location, return_save, 0,
                    HTS_TRUE, NULL);

  if (r.statuscode == -1) {
    lien_back *itemback = NULL;

    if (back_unserialize_ref(opt, adr, fil, &itemback) == 0) {
      const char *const loc =
          itemback->r.location != NULL ? itemback->r.location : "";

      if (!hts_buf_is_none(return_location))
        (void) hts_buf_cpy_clip(return_location, loc);
      r = itemback->r;
      /* header fields only, like cache_readex(): the entry torn down below
         owns these (#826) */
      r.adr = NULL;
      r.headers = NULL;
      r.location = NULL;
      if (!hts_buf_is_none(return_save) &&
          !cache_return_save(&r, return_save, itemback->url_sav)) {
        r.statuscode = STATUSCODE_INVALID;
      }
      /* cleanup */
      back_clear_entry(itemback);       /* delete entry content */
      freet(itemback);          /* delete item */
      itemback = NULL;
      return r;
    }
  }
  return r;
}

static htsblk cache_readex_new(httrackp *opt, cache_back *cache,
                               const char *adr, const char *fil,
                               const char *save, hts_buf location,
                               hts_buf return_save, int readonly,
                               hts_boolean include_kept, hts_boolean *on_disk);

hts_boolean hts_kept_may_move(const httrackp *opt, const char *prev,
                              const char *to) {
  /* a link of this run saved under prev may have written its bytes there */
  return strcmp(prev, to) == 0 || !hts_savename_claimed(opt, prev);
}

hts_boolean hts_move_kept(httrackp *opt, const char *from, const char *to) {
  char catbuff[CATBUFF_SIZE];
  char catbuff2[CATBUFF_SIZE];

  fconv(catbuff, sizeof(catbuff), from);
  fconv(catbuff2, sizeof(catbuff2), to);
  /* No other link of this run is saved under to, so a file there is stale. */
  if ((fexist_utf8(catbuff2) && UNLINK(catbuff2) != 0) ||
      structcheck_utf8(to) != 0 ||
      (RENAME(catbuff, catbuff2) != 0 &&
       (!hts_rmdir_empty(to) || RENAME(catbuff, catbuff2) != 0))) {
    hts_log_print(opt, LOG_WARNING | LOG_ERRNO, "Unable to rename %s to %s",
                  from, to);
    return HTS_FALSE;
  }
  hts_log_print(opt, LOG_DEBUG, "File '%s' renamed to '%s' on update", from,
                to);
  return HTS_TRUE;
}

/* Read a cache entry; a NULL save reads the headers only. */
static htsblk cache_readex_(httrackp *opt, cache_back *cache, const char *adr,
                            const char *fil, const char *save, hts_buf location,
                            hts_buf return_save, int readonly,
                            hts_boolean include_kept, hts_boolean *on_disk) {
  if (on_disk != NULL)
    *on_disk = HTS_FALSE;
  if (cache->zipInput != NULL) {
    return cache_readex_new(opt, cache, adr, fil, save, location, return_save,
                            readonly, include_kept, on_disk);
  } else { /* no cache loaded */
    htsblk r;

    hts_init_htsblk(&r);
    strcpybuff(r.msg, "File Cache Entry Not Found");
    if (!hts_buf_is_none(location)) {
      r.location = location.p;
      r.location[0] = '\0';
    }
    return r;
  }
}

/* Read a cache entry; a NULL save reads the headers only. */
htsblk cache_readex(httrackp *opt, cache_back *cache, const char *adr,
                    const char *fil, const char *save, hts_buf location,
                    hts_buf return_save, int readonly) {
  return cache_readex_(opt, cache, adr, fil, save, location, return_save,
                       readonly, HTS_FALSE, NULL);
}

hts_boolean cache_body_on_disk(httrackp *opt, cache_back *cache,
                               const char *adr, const char *fil,
                               hts_buf return_save) {
  hts_boolean on_disk = HTS_FALSE;

  return_save.p[0] = '\0';
  (void) cache_readex_(opt, cache, adr, fil, NULL, hts_buf_none(), return_save,
                       1, HTS_FALSE, &on_disk);
  return on_disk && return_save.p[0] != '\0';
}

static htsblk cache_readex_new(httrackp *opt, cache_back *cache,
                               const char *adr, const char *fil,
                               const char *target_save, hts_buf location,
                               hts_buf return_save, int readonly,
                               hts_boolean include_kept, hts_boolean *on_disk) {
  char BIGSTK location_default[HTS_LOCATION_SIZE];
  char BIGSTK buff[CACHE_KEY_SIZE];
  char BIGSTK previous_save[HTS_URLMAXSIZE * 2];
  char BIGSTK previous_save_[HTS_URLMAXSIZE * 2];
  char catbuff[CATBUFF_SIZE];
  intptr_t hash_pos;
  int hash_pos_return;
  int kept = 0;
  htsblk r;

  hts_init_htsblk(&r);
  //memset(&r, 0, sizeof(htsblk)); r.soc=INVALID_SOCKET;
  location_default[0] = '\0';
  previous_save[0] = previous_save_[0] = '\0';

  if (hts_buf_is_none(location))
    location = HTS_BUF(location_default);
  r.location = location.p;
  r.location[0] = '\0';
  {
    size_t used = 0;

    /* a key too long for the table is just a miss */
    if (!slcatprintfbuff(buff, sizeof(buff), &used, "%s%s", adr, fil)) {
      hash_pos_return = 0;
    } else {
      hash_pos_return = coucal_read(cache->hashtable, buff, &hash_pos);
    }
  }
  /* avoid errors on data entries */
  if (adr[0] == '/' && adr[1] == '/' && adr[2] == '[') {
    hash_pos_return = 0;
  }

  if (hash_pos_return != 0) {
    if (hts_cache_seek_entry((unzFile) cache->zipInput, hash_pos, buff, NULL)) {
      /* Read header (Max 8KiB) */
      if (unzOpenCurrentFile((unzFile) cache->zipInput) == Z_OK) {
        char BIGSTK headerBuff[8192 + 2];
        int readSizeHeader;

        int dataincache = 0;

        /* For BIG comments */
        headerBuff[0]
          = headerBuff[sizeof(headerBuff) - 1]
          = headerBuff[sizeof(headerBuff) - 2]
          = headerBuff[sizeof(headerBuff) - 3] = '\0';

        if ((readSizeHeader =
             unzGetLocalExtrafield((unzFile) cache->zipInput, headerBuff,
                                   sizeof(headerBuff) - 2)) > 0)
          /*if (unzGetCurrentFileInfo((unzFile) cache->zipInput, NULL,
             NULL, 0, NULL, 0, headerBuff, sizeof(headerBuff) - 2) == Z_OK ) */
        {
          const hts_cache_field fields[] = {
              {"X-In-Cache", HTS_CACHE_FIELD_INT, &dataincache, 0},
              {"X-Statuscode", HTS_CACHE_FIELD_INT, &r.statuscode, 0},
              {"X-Kept", HTS_CACHE_FIELD_INT, &kept, 0},
              {"X-StatusMessage", HTS_CACHE_FIELD_STRING, r.msg, sizeof(r.msg)},
              {"X-Size", HTS_CACHE_FIELD_LLINT, &r.size, 0},
              {"Content-Type", HTS_CACHE_FIELD_STRING, r.contenttype,
               sizeof(r.contenttype)},
              {"X-Charset", HTS_CACHE_FIELD_STRING, r.charset,
               sizeof(r.charset)},
              {"Last-Modified", HTS_CACHE_FIELD_STRING, r.lastmodified,
               sizeof(r.lastmodified)},
              {"Etag", HTS_CACHE_FIELD_STRING, r.etag, sizeof(r.etag)},
              {"Location", HTS_CACHE_FIELD_STRING, r.location, location.size},
              {"Content-Disposition", HTS_CACHE_FIELD_STRING, r.cdispo,
               sizeof(r.cdispo)},
              {"X-Save", HTS_CACHE_FIELD_STRING, previous_save_,
               sizeof(previous_save_)},
          };

          headerBuff[readSizeHeader] = '\0';
          if (!hts_cache_read_fields(
                  hts_span_at(headerBuff, (size_t) readSizeHeader), fields,
                  sizeof(fields) / sizeof(fields[0]), NULL, NULL)) {
            hts_log_print(opt, LOG_WARNING,
                          "cached headers hold a NUL byte, "
                          "not using the cache entry: %s%s",
                          adr_nologin(opt, adr), fil);
            r.statuscode = STATUSCODE_INVALID;
            strcpybuff(r.msg, "Cache Read Error : NUL In Header");
          }
          /* The cache stores only server answers, never an internal code. */
          if (!statuscode_is_http(r.statuscode)) {
            r.statuscode = STATUSCODE_INVALID;
          }

          if (!hts_location_is_safe(r.location)) {
            hts_log_print(opt, LOG_WARNING,
                          "cached Location naming a post token, dropped: %s%s",
                          adr_nologin(opt, adr), fil);
            r.location[0] = '\0';
          }

          /* X-Save is stored relative to path_html_utf8. */
          if (previous_save_[0] != '\0') {
            const char *const path_html = StringBuff(opt->path_html_utf8);
            const size_t pathLen = strlen(path_html);
            const hts_boolean carries_path =
                hts_cache_save_holds_root(previous_save_, path_html);
            const char *const prefix = carries_path ? "" : path_html;
            size_t used = 0;

            /* A forged X-Save must not escape the mirror. An absolute name
               (pre-3.40) is accepted only under a non-empty root. */
            if (carries_path
                    ? !hts_path_is_contained(previous_save_ + pathLen)
                    : !hts_path_is_relative_contained(previous_save_)) {
              hts_log_print(opt, LOG_WARNING,
                            "cached filename leaving the mirror, "
                            "not using the cache entry: %s%s",
                            adr_nologin(opt, adr), fil);
              r.statuscode = STATUSCODE_INVALID;
              strcpybuff(r.msg, "Cache Read Error : Bad Filename");
            }
            /* refuse the entry: a clipped name would point at a file we never
               stored */
            else if (!slcatprintfbuff(previous_save, sizeof(previous_save),
                                      &used, "%s%s", prefix, previous_save_)) {
              hts_log_print(opt, LOG_WARNING,
                            "cached filename too long once rebuilt under '%s', "
                            "not using the cache entry: %s%s",
                            path_html, adr_nologin(opt, adr), fil);
              r.statuscode = STATUSCODE_INVALID;
              strcpybuff(r.msg, "Cache Read Error : Filename Too Long");
            }
          }
          if (!hts_buf_is_none(return_save) &&
              !cache_return_save(&r, return_save, previous_save)) {
            r.statuscode = STATUSCODE_INVALID;
          }

          /* Kept for its name alone: serving it, or building a conditional
             request from it, would stand in for a fetch that never happened. */
          if (kept && !include_kept) {
            r.statuscode = STATUSCODE_INVALID;
            strcpybuff(r.msg, "Cache Entry Kept For Naming Only");
          }

          /* A headers-only entry may exceed INT_MAX, but zipped data cannot. */
          if (r.size < 0 || (dataincache && r.size >= INT_MAX)) {
            r.statuscode = STATUSCODE_INVALID;
            strcpybuff(r.msg, "Cache Read Error : Bad Size");
          }

          /* Complete fields */
          r.totalsize = r.size;
          r.adr = NULL;
          r.out = NULL;
          r.fp = NULL;

          /* a body read is taken from this file, or from target_save */
          if (on_disk != NULL)
            *on_disk = !dataincache && r.statuscode == HTTP_OK;

          /* Do not get data ? Do some final tests. */
          if (target_save == NULL) {
            // si save==null, ne rien charger (juste en tête)
            if (r.statuscode == HTTP_OK && !is_hypertext_mime(opt, r.contenttype, fil)) {       // pas HTML, écrire sur disk directement
              r.is_write = 1;   /* supposed to be on disk (informational) */
            }

            /* Ensure the file is present, because returning a reference to a missing file is useless! */
            if (!dataincache) { /* Data are supposed to be on disk */
              if (!fexist_utf8(fconv(catbuff, sizeof(catbuff), previous_save))) {        // un fichier existe déja
                if (!opt->norecatch) {
                  hts_log_print(opt, LOG_DEBUG, "Cache: could not find %s",
                                previous_save);
                  r.statuscode = STATUSCODE_INVALID;
                  strcpybuff(r.msg, "Previous cache file not found");
                }
              } else if (!include_kept &&
                         fsize_utf8(fconv(catbuff, sizeof(catbuff),
                                          previous_save)) != r.size) {
                /* A 304 would validate a cut copy, then delete it. */
                hts_log_print(opt, LOG_DEBUG,
                              "Cache: %s does not have the cached size",
                              previous_save);
                r.statuscode = STATUSCODE_INVALID;
                strcpybuff(r.msg, "Previous cache file has another size");
              }
            }                   // otherwise, the ZIP file is supposed to be consistent with data.
          }
          /* Read data ? */
          else if (r.statuscode !=
                   STATUSCODE_INVALID) { /* ne pas lire uniquement header */
            int ok = 0;

#if HTS_DIRECTDISK
            // Data, or a page too large to load, goes to disk.
            if (!readonly && r.statuscode == HTTP_OK &&
                (!is_hypertext_mime(opt, r.contenttype, fil) ||
                 !hts_inmem_size_fits(r.size)) &&
                strnotempty(target_save)) {
              r.is_write = 1;   // écrire

              // Data is supposed to be on disk
              if (!dataincache) {
                r.msg[0] = '\0';

                // File exists on disk with declared cache name (this is expected!)
                if (fexist_utf8(
                        fconv(catbuff, sizeof(catbuff), previous_save))) {
                  // Expected size ?
                  const LLint fsize = fsize_utf8(
                      fconv(catbuff, sizeof(catbuff), previous_save));
                  if (fsize == r.size) {
                    // Target name is the previous name, and the file looks good: nothing to do!
                    if (strcmp(previous_save, target_save) == 0) {
                      // So far so good
                      ok = 1; // nothing left to do
                    }
                    // Different filenames: rename now!
                    else {
                      if (hts_kept_may_move(opt, previous_save, target_save) &&
                          hts_move_kept(opt, previous_save, target_save)) {
                        ok = 1; // nothing left to do
                      } else {
                        r.statuscode = STATUSCODE_INVALID;
                        strcpybuff(r.msg, "Unable to rename file on disk");
                      }
                    }
                  } else {
                    hts_log_print(opt, LOG_WARNING,
                                  "warning: file size on disk (" LLintP
                                  ") does not have the expected size (" LLintP
                                  "))", (LLint) fsize, (LLint) r.size);
                  }
                }
                // File exists with the target name and not previous one ?
                // Suppose a broken mirror, with a file being renamed: OK
                else if (fexist_utf8(
                             fconv(catbuff, sizeof(catbuff), target_save))) {
                  // Expected size ?
                  const LLint fsize =
                      fsize_utf8(fconv(catbuff, sizeof(catbuff), target_save));

                  if (fsize == r.size) {
                    // So far so good
                    ok = 1; // nothing left to do
                  } else {
                    hts_log_print(opt, LOG_WARNING,
                                  "warning: renamed file size on disk (" LLintP
                                  ") does not have the expected size (" LLintP
                                  "))", (LLint) fsize, (LLint) r.size);
                  }
                }
                // File is present and sane ?
                if (ok) {
                  // Register file not to wipe it later
                  filenote(&opt->state.strc, target_save, NULL);        // noter comme connu
                  file_notify(opt, adr, fil, target_save, 0, 0, 1);     // data in cache
                }
                // Nope
                else {
                  // Default behavior
                  if (!opt->norecatch) {
                    r.statuscode = STATUSCODE_INVALID;
                    if (r.msg[0] == '\0') {
                      strcpybuff(r.msg, "Previous cache file not found");
                    }
                  }
                  // Do not recatch broken/erased files
                  else {
                    file_notify(opt, adr, fil, target_save, 1, 0, 0);
                    if (!filecreateempty(&opt->state.strc, target_save))
                      hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                                    "Unable to create empty file %s",
                                    target_save);
                    //
                    r.statuscode = STATUSCODE_INVALID;
                    strcpybuff(r.msg, "File deleted by user not recaught");
                  }
                }
              }
              // Load data from cache (not from a disk file)
              else {
                file_notify(opt, adr, fil, target_save, 1, 1, 1);       // data in cache
                r.out = filecreate(&opt->state.strc, target_save);
                if (r.out != NULL) {
                  char BIGSTK buff[32768 + 4];
                  LLint size = r.size;

                  if (size > 0) {
                    int nl;

                    do {
                      nl = unzReadCurrentFile(
                          (unzFile) cache->zipInput, buff,
                          (unsigned) hts_min_i64(size, 32768));
                      if (nl < 0) { /* a zlib error code, not a length */
                        r.statuscode = STATUSCODE_INVALID;
                        strcpybuff(r.msg, "Cache Read Error : Read Data");
                      } else if (nl > 0) {
                        size -= nl;
                        if (!hts_fwrite_exact(buff, (size_t) nl,
                                              r.out)) { // erreur
                          int last_errno = errno;

                          cache_read_failed(&r,
                                            "Cache Read Error : Read To Disk",
                                            last_errno);
                        }
                      }
                    } while((nl > 0) && (size > 0) && (r.statuscode != -1));
                    /* the member ran out before X-Size: a truncated entry,
                       which the loop cannot tell from a clean EOF */
                    if (size > 0 && r.statuscode != STATUSCODE_INVALID) {
                      r.statuscode = STATUSCODE_INVALID;
                      htsblk_failf(&r,
                                   "Cache Read Error : Truncated entry, " LLintP
                                   " byte(s) missing",
                                   (LLint) size);
                    }
                  }

#ifndef _WIN32
                  (void) fchmod(fileno(r.out), HTS_ACCESS_FILE);
#endif
                  /* the final flush can fail too (ENOSPC) */
                  if (fclose(r.out) != 0 &&
                      r.statuscode != STATUSCODE_INVALID) {
                    cache_read_failed(&r, "Cache Read Error : Read To Disk",
                                      errno);
                  }
                  r.out = NULL;
                  /* a partial file must not pass for the entry later */
                  if (r.statuscode == STATUSCODE_INVALID)
                    (void) UNLINK(fconv(catbuff, sizeof(catbuff), target_save));
                } else {
                  r.statuscode = STATUSCODE_INVALID;
                  strcpybuff(r.msg,
                             "Cache Write Error : Unable to Create File");
                }
              }

            } else
#endif
            { // read in memory
              size_t n = 0;
              /* the reads below count in int */
              const hts_boolean bad_size =
                  hts_ckd_size(&n, r.size) || n >= INT_MAX;

              // We need to get bytes on memory, but the previous version is (supposed to be) on disk.
              if (!dataincache) {
                // Empty previous save name, or file does not exist ?
                if (!strnotempty(previous_save) || !fexist_utf8(previous_save)) {       // Pas de donnée en cache, bizarre car html!!!
                  // Hack: if error page data is missing (pre-3.45 releases), create one. We won't use it anyway.
                  if (!HTTP_IS_OK(r.statuscode)) {
                    const int size = 512;

                    r.adr = malloct(size);
                    // clang-format off
                    hts_buf_printf_clip(
                        hts_buf_at(r.adr, size),
                        "<html><!-- Missing Error Page ; Generated by HTTrack Website Copier -->"
                        "<head><title>HTTP Error %u</title></head>"
                        "<body><h1>HTTP Error %u</h1></body></html>",
                        r.statuscode, r.statuscode);
                    // clang-format on
                    r.size = strlen(r.adr);
                    assertf(r.size < size);
                    strcpybuff(r.contenttype, "text/html");
                    strcpybuff(r.charset, "utf-8");
                    // Fake total size, too.
                    r.totalsize = r.size;
                    // Not on disk anymore!
                    r.is_write = 0;
                  }
                  // Otherwise, this is a real error.
                  else {
                    r.statuscode = STATUSCODE_INVALID;
                    strcpybuff(r.msg,
                               "Previous cache file not found (empty filename)");
                  }
                } else if (bad_size) {
                  r.statuscode = STATUSCODE_INVALID;
                  strcpybuff(r.msg, "Cache Read Error : Bad Size");
                } else { /* Read in memory from disk */
                  FILE *const fp = FOPEN(fconv(catbuff, sizeof(catbuff), previous_save), "rb");

                  if (fp != NULL) {
                    r.adr = (char *) malloct(n + 1);
                    if (r.adr != NULL) {
                      if (n > 0 && !hts_fread_exact(r.adr, n, fp)) {
                        int last_errno = errno;

                        cache_read_failed(&r, "Read error in cache disk data",
                                          last_errno);
                      } else
                        r.adr[n] = '\0';
                    } else {
                      r.statuscode = STATUSCODE_INVALID;
                      strcpybuff(r.msg,
                                 "Read error (memory exhausted) from cache");
                    }
                    fclose(fp);
                  } else {
                    r.statuscode = STATUSCODE_INVALID;
                    strcpybuff(r.msg,
                               "Read error (unable to open disk file) from cache");
                  }
                }
              }
              // Data in cache.
              else {
                r.adr = bad_size ? NULL : (char *) malloct(n + 1);
                if (r.adr != NULL) {
                  if (unzReadCurrentFile((unzFile) cache->zipInput, r.adr,
                                         (unsigned) n) != r.size) {
                    freet(r.adr);
                    r.adr = NULL;
                    r.statuscode = STATUSCODE_INVALID;
                    strcpybuff(r.msg, "Cache Read Error : Read Data");
                  } else
                    *(r.adr + r.size) = '\0';
                } else {        // erreur
                  r.statuscode = STATUSCODE_INVALID;
                  strcpybuff(r.msg, "Cache Memory Error");
                }
              }
            }
          }

        } else {
          r.statuscode = STATUSCODE_INVALID;
          strcpybuff(r.msg, "Cache Read Error : Read Header Data");
        }
        /* minizip reports a CRC mismatch only here, once the member is read. */
        if (unzCloseCurrentFile((unzFile) cache->zipInput) != Z_OK &&
            r.statuscode != STATUSCODE_INVALID) {
          r.statuscode = STATUSCODE_INVALID;
          strcpybuff(r.msg, "Cache Read Error : CRC");
        }
      } else {
        r.statuscode = STATUSCODE_INVALID;
        strcpybuff(r.msg, "Cache Read Error : Open File");
      }

    } else {
      r.statuscode = STATUSCODE_INVALID;
      strcpybuff(r.msg, "Cache Read Error : Bad Offset");
    }
  } else {
    r.statuscode = STATUSCODE_INVALID;
    strcpybuff(r.msg, "File Cache Entry Not Found");
  }
  /* a failed read returns no body, whatever it had loaded */
  if (r.statuscode == STATUSCODE_INVALID && r.adr != NULL) {
    freet(r.adr);
    r.size = 0;
  }
  if (r.location == location_default) { /* don't export internal buffer */
    r.location = NULL;
  }
  return r;
}

/* Replace the new-generation file by the old one, when the old one exists. A
   failed hts_rename_over() always leaves one generation behind, since it parks
   the file in the way instead of deleting it. */
static hts_boolean reconcile_promote(httrackp *opt, const char *oldname,
                                     const char *newname) {
  if (!fexist_utf8(hts_logpath(opt, oldname)))
    return HTS_TRUE;
  return hts_rename_over(opt, hts_logpath(opt, oldname),
                         hts_logpath(opt, newname));
}

/* Same, for a sidecar. A sidecar with no old counterpart is dropped rather than
   kept, because it lists the run being replaced and the update purge would read
   it against the promoted cache. */
static hts_boolean reconcile_promote_sidecar(httrackp *opt, const char *oldname,
                                             const char *newname) {
  if (!fexist_utf8(hts_logpath(opt, oldname))) {
    UNLINK(hts_logpath(opt, newname));
    return HTS_TRUE;
  }
  return reconcile_promote(opt, oldname, newname);
}

/* Count the entries of a cache generation, or -1 if it will not open. */
static LLint reconcile_entries(httrackp *opt, const char *name) {
  unz_global_info64 gi;
  unzFile zip;
  LLint entries = -1;

  if ((zip = hts_unzOpen_utf8(hts_logpath(opt, name))) == NULL)
    return -1;
  /* A damaged directory claiming a count that casts negative just loses the
     comparison below, which is the safe way to lose. */
  if (unzGetGlobalInfo64(zip, &gi) == UNZ_OK)
    entries = (LLint) gi.number_entry;
  unzClose(zip);
  return entries;
}

/* Promote cache and sidecars together, so old.lst never describes a different
   run than old.zip. */
static void reconcile_promote_generation(httrackp *opt) {
  hts_boolean ok =
      reconcile_promote(opt, "hts-cache/old.zip", "hts-cache/new.zip");

  if (!reconcile_promote_sidecar(opt, "hts-cache/old.lst", "hts-cache/new.lst"))
    ok = HTS_FALSE;
  if (!reconcile_promote_sidecar(opt, "hts-cache/old.txt", "hts-cache/new.txt"))
    ok = HTS_FALSE;
  if (!ok)
    hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                  "Cache: the previous generation was restored only in part");
}

/* One cache entry, opened raw so it can be copied as stored. */
typedef struct reconcile_entry {
  unz_file_info64 info;
  int method;
  int level;
  int extra_len;
  hts_boolean on_disk;
  char name[CACHE_ENTRYNAME_SIZE];
  char save[HTS_URLMAXSIZE * 2]; /* lowercased, relative to the mirror */
  char extra[65536];             /* the local extra field holds the headers */
} reconcile_entry;

/* Open the current entry of zip raw and read its name and headers. An entry
   with no readable X-Save comes back with an empty save. */
static hts_boolean reconcile_open_entry(httrackp *opt, unzFile zip,
                                        reconcile_entry *e) {
  const char *const root = StringBuff(opt->path_html_utf8);
  int dataincache = 0;
  const hts_cache_field fields[] = {
      {"X-In-Cache", HTS_CACHE_FIELD_INT, &dataincache, 0},
      {"X-Save", HTS_CACHE_FIELD_STRING, e->save, sizeof(e->save)},
  };

  e->save[0] = '\0';
  if (unzGetCurrentFileInfo64(zip, &e->info, e->name, sizeof(e->name), NULL, 0,
                              NULL, 0) != UNZ_OK ||
      e->info.size_filename >= sizeof(e->name) ||
      unzOpenCurrentFile2(zip, &e->method, &e->level, 1) != UNZ_OK)
    return HTS_FALSE;
  e->name[e->info.size_filename] = '\0';
  e->extra_len = unzGetLocalExtrafield(zip, e->extra, sizeof(e->extra));
  if (e->extra_len < 0) {
    unzCloseCurrentFile(zip);
    return HTS_FALSE;
  }
  if (!hts_cache_read_fields(hts_span_at(e->extra, (size_t) e->extra_len),
                             fields, sizeof(fields) / sizeof(fields[0]), NULL,
                             NULL))
    e->save[0] = '\0';
  e->on_disk = dataincache != 1;
  /* the reader takes an X-Save that carries the mirror path as-is */
  if (root[0] != '\0' && strncmp(e->save, root, strlen(root)) == 0)
    memmove(e->save, e->save + strlen(root),
            strlen(e->save + strlen(root)) + 1);
  /* the link table names files case-insensitively */
  hts_lowcase(e->save);
  return HTS_TRUE;
}

/* The key of the (save, URL) pair, for the table of pairs. */
static hts_boolean reconcile_pair_key(hts_buf key, const char *save,
                                      const char *name) {
  size_t used = 0;

  return slcatprintfbuff(key.p, key.size, &used, "%s\n%s", save, name);
}

/* Does an on-disk entry of old.zip name a file the newer run saved for
   another URL? With escaped, the table holds the newer run's escaped log. */
static hts_boolean reconcile_save_taken(coucal saves, coucal pairs,
                                        const reconcile_entry *e,
                                        hts_boolean escaped) {
  char BIGSTK esave[sizeof(e->save) * 3];
  char BIGSTK ename[sizeof(e->name) * 3];
  char BIGSTK key[sizeof(esave) + sizeof(ename) + 2];
  const char *save = e->save;
  const char *name = e->name;
  intptr_t claims = 0;
  intptr_t own = 0;

  if (!e->on_disk || e->save[0] == '\0')
    return HTS_FALSE;
  if (escaped) {
    (void) escape_check_url(e->save, esave, sizeof(esave));
    hts_lowcase(esave);
    (void) escape_check_url(e->name, ename, sizeof(ename));
    save = esave;
    name = ename;
  }
  if (!coucal_read(saves, save, &claims))
    return HTS_FALSE;
  /* a key too long to build is not in the table, so it counts as foreign */
  if (reconcile_pair_key(HTS_BUF(key), save, name))
    (void) !coucal_read(pairs, key, &own);
  return claims > own;
}

/* Copy the open raw entry e of from into to. */
static hts_boolean reconcile_copy_entry(unzFile from, zipFile to,
                                        const reconcile_entry *e) {
  char buf[16384];
  zip_fileinfo fi;
  int n;

  memset(&fi, 0, sizeof(fi));
  fi.dosDate = e->info.dosDate;
  fi.internal_fa = e->info.internal_fa;
  fi.external_fa = e->info.external_fa;
  if (zipOpenNewFileInZip2(to, e->name, &fi, e->extra, (uInt) e->extra_len,
                           NULL, 0, NULL, e->method, e->level, 1) != ZIP_OK)
    return HTS_FALSE;
  while ((n = unzReadCurrentFile(from, buf, sizeof(buf))) > 0) {
    if (zipWriteInFileInZip(to, buf, (unsigned) n) != ZIP_OK)
      return HTS_FALSE;
  }
  return zipCloseFileInZipRaw64(to, e->info.uncompressed_size, e->info.crc) ==
             ZIP_OK &&
         n == 0;
}

/* Move to the first entry of zip; an empty zip is at its end already. */
static int reconcile_first_entry(unzFile zip) {
  unz_global_info64 gi;

  if (unzGetGlobalInfo64(zip, &gi) == UNZ_OK && gi.number_entry == 0)
    return UNZ_END_OF_LIST_OF_FILE;
  return unzGoToFirstFile(zip);
}

/* Index the save names of new.zip: how many URLs claim each, and which
   (save, URL) pairs exist. */
static hts_boolean reconcile_index_saves(httrackp *opt, reconcile_entry *e,
                                         coucal saves, coucal pairs) {
  char BIGSTK key[HTS_URLMAXSIZE * 2 + CACHE_ENTRYNAME_SIZE + 2];
  unzFile zip = hts_unzOpen_utf8(hts_logpath(opt, "hts-cache/new.zip"));
  int err;

  if (zip == NULL)
    return HTS_FALSE;
  for (err = reconcile_first_entry(zip); err == UNZ_OK;
       err = unzGoToNextFile(zip)) {
    if (!reconcile_open_entry(opt, zip, e))
      continue;
    unzCloseCurrentFile(zip);
    if (e->save[0] != '\0') {
      (void) coucal_inc(saves, e->save);
      if (reconcile_pair_key(HTS_BUF(key), e->save, e->name))
        (void) coucal_inc(pairs, key);
    }
  }
  unzClose(zip);
  return err == UNZ_END_OF_LIST_OF_FILE;
}

/* Index the (save, URL) pairs of damaged.txt, the log of a run whose cache is
   beyond repair, escaped as that log writes them. */
static hts_boolean reconcile_index_log(httrackp *opt, coucal saves,
                                       coucal pairs) {
  char BIGSTK root[HTS_URLMAXSIZE * 2 * 3];
  char BIGSTK line[HTS_URLMAXSIZE * 16];
  char BIGSTK key[sizeof(line) + 2];
  FILE *const fp = FOPEN(hts_logpath(opt, "hts-cache/damaged.txt"), "rb");
  hts_boolean ok;

  if (fp == NULL)
    return HTS_FALSE;
  (void) escape_check_url(StringBuff(opt->path_html_utf8), root, sizeof(root));
  /* a read error never sets EOF */
  while (!feof(fp) && !ferror(fp)) {
    /* fields 8 and 9 are the URL and file, whole only if a 10th follows */
    char *field[10];
    char *save;
    size_t n = 0;
    char *p = line;

    (void) hts_readline(fp, HTS_BUF(line), 0);
    while (n < sizeof(field) / sizeof(field[0]) && p != NULL) {
      field[n++] = p;
      if ((p = strchr(p, '\t')) != NULL)
        *p++ = '\0';
    }
    if (n < 10 || strcmp(field[0], "date") == 0)
      continue;
    save = field[8];
    if (root[0] != '\0' && strncmp(save, root, strlen(root)) == 0)
      save += strlen(root);
    if (save[0] == '\0')
      continue;
    hts_lowcase(save);
    (void) coucal_inc(saves, save);
    if (reconcile_pair_key(HTS_BUF(key), save, field[7]))
      (void) coucal_inc(pairs, key);
  }
  ok = !ferror(fp);
  fclose(fp);
  return ok;
}

/* Copy old.zip without its entries whose file the newer run saved for
   another URL. Returns the count dropped, or -1 on error. */
static int reconcile_filter_old(httrackp *opt, reconcile_entry *e, coucal saves,
                                coucal pairs, hts_boolean escaped,
                                hts_boolean write) {
  char BIGSTK tmp[HTS_URLMAXSIZE * 2];
  unzFile zip = hts_unzOpen_utf8(hts_logpath(opt, "hts-cache/old.zip"));
  zipFile out = NULL;
  hts_boolean ok = zip != NULL;
  hts_boolean created = HTS_FALSE;
  char comment[1024] = "";
  int dropped = 0;
  int err;

  strcpybuff(tmp, hts_logpath(opt, "hts-cache/reconcile.zip"));
  if (ok && write) {
    /* the archive comment the crawl writes at close */
    const int len = unzGetGlobalComment(zip, comment, sizeof(comment) - 1);

    comment[len > 0 ? len : 0] = '\0';
    created = hts_create_private(tmp);
    ok = created && (out = hts_zipOpen_utf8(tmp, 0)) != NULL;
  }
  for (err = ok ? reconcile_first_entry(zip) : UNZ_END_OF_LIST_OF_FILE;
       ok && err == UNZ_OK; err = unzGoToNextFile(zip)) {
    /* a damaged entry is skipped, as the index load does */
    if (!reconcile_open_entry(opt, zip, e))
      continue;
    if (reconcile_save_taken(saves, pairs, e, escaped)) {
      dropped++;
      if (write)
        hts_log_print(opt, LOG_NOTICE,
                      "Cache: %s now holds another URL, dropping the previous "
                      "entry for %s",
                      e->save, e->name);
    } else if (write) {
      ok = reconcile_copy_entry(zip, out, e);
    }
    unzCloseCurrentFile(zip);
  }
  if (err != UNZ_END_OF_LIST_OF_FILE)
    ok = HTS_FALSE;
  if (out != NULL &&
      zipClose(out, comment[0] != '\0' ? comment : NULL) != ZIP_OK)
    ok = HTS_FALSE;
  if (zip != NULL)
    unzClose(zip);
  if (write && ok)
    ok = hts_rename_over(opt, tmp, hts_logpath(opt, "hts-cache/old.zip"));
  if (created && !ok)
    UNLINK(tmp);
  return ok ? dropped : -1;
}

/* Drop the on-disk entries of old.zip whose file a newer run saved for another
   URL, so none names a file holding another URL's bytes. The newer run is
   new.zip, or with from_log the damaged.txt of a cache beyond repair. */
static hts_boolean reconcile_drop_taken(httrackp *opt, hts_boolean from_log) {
  reconcile_entry *e = malloct(sizeof(*e));
  coucal saves = coucal_new(0);
  coucal pairs = coucal_new(0);
  hts_boolean ok = e != NULL && saves != NULL && pairs != NULL &&
                   (from_log ? reconcile_index_log(opt, saves, pairs)
                             : reconcile_index_saves(opt, e, saves, pairs));

  if (ok) {
    const int taken =
        reconcile_filter_old(opt, e, saves, pairs, from_log, HTS_FALSE);

    ok = taken == 0 ||
         (taken > 0 && reconcile_filter_old(opt, e, saves, pairs, from_log,
                                            HTS_TRUE) == taken);
  }
  if (pairs != NULL)
    coucal_delete(&pairs);
  if (saves != NULL)
    coucal_delete(&saves);
  freet(e);
  return ok;
}

void hts_cache_reconcile(httrackp *opt, hts_cache_reconcile_mode mode) {
  switch (mode) {
  case CACHE_RECONCILE_PROMOTE:
    /* Previous run rotated new.* to old.* then died before writing: promote
       the old generation back, whichever format it uses. */
    if (!fexist_utf8(hts_logpath(opt, "hts-cache/new.zip")) &&
        !reconcile_promote(opt, "hts-cache/old.zip", "hts-cache/new.zip"))
      hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                    "Cache: could not restore the previous generation");
    break;
  case CACHE_RECONCILE_INTERRUPTED:
    /* Aborted run: keep the generation reaching further, because the next run's
       rotation erases the other one. */
    if (!opt->cache || !fexist_utf8(hts_logpath(opt, "hts-in_progress.lock")))
      break;
    {
      const LLint kept = reconcile_entries(opt, "hts-cache/new.zip");

      /* A new.zip that is absent belongs to PROMOTE, and one that will not open
         still holds the local headers cache_init() rotates for cache_repair().
         Both read -1 here, and neither is ours to overwrite. */
      if (kept >= 0 && reconcile_entries(opt, "hts-cache/old.zip") > kept) {
        /* on failure promote anyway: a refetch of every URL the stopped run
           missed costs more than a rare stale pairing */
        if (!reconcile_drop_taken(opt, HTS_FALSE))
          hts_log_print(opt, LOG_WARNING,
                        "Cache: could not check the previous cache against "
                        "this run's files, some old entries may name files "
                        "this run replaced");
        reconcile_promote_generation(opt);
      }
    }
    break;
  case CACHE_RECONCILE_ROLLBACK:
    /* Nothing transferred: restore the previous generation. */
    reconcile_promote_generation(opt);
    break;
  }
}

hts_boolean cache_header(httrackp *opt, cache_back *cache, const char *adr,
                         const char *fil, htsblk *r) {
  *r = cache_read(opt, cache, adr, fil, NULL, hts_buf_none()); // test only
  return r->statuscode != -1;
}

const char *cache_repair(httrackp *opt, const char *name,
                         unsigned long *entries, unsigned long *bytes) {
  char BIGSTK repairname[HTS_URLMAXSIZE * 2];
  unzFile zip;

  *entries = 0;
  *bytes = 0;
  if (!slprintfbuff(repairname, sizeof(repairname), "%s%s",
                    StringBuff(opt->path_log), "hts-cache/repair.zip"))
    return "the repair path is too long";
  /* both list the URLs of new.zip */
  if (!hts_create_private(repairname) ||
      !hts_create_private(hts_logpath(opt, "hts-cache/repair.tmp")))
    return "could not create the repair files";
  if (unzRepair(name, repairname, hts_logpath(opt, "hts-cache/repair.tmp"),
                entries, bytes) != Z_OK)
    return "could not repair the cache";
  /* unzRepair writes an end-of-central-directory record whatever it found, so
     an input holding no local file header at all yields a valid empty archive
     and a short write yields a truncated one. Only an archive that holds
     something and opens may replace the cache (#824). */
  if (*entries == 0)
    return "the repaired cache holds no entry, keeping the damaged one";
  if ((zip = hts_unzOpen_utf8(repairname)) == NULL)
    return "the repaired cache does not open, keeping the damaged one";
  unzClose(zip);
  if (!hts_rename_over(opt, repairname, name))
    return "could not put the repaired cache in place";
  return NULL;
}

/* May new.zip replace old.zip? Not when it is beyond repair and old.zip holds a
   generation the rotation would destroy. */
static hts_boolean cache_new_generation_usable(httrackp *opt) {
  unsigned long entries = 0;
  unsigned long bytes = 0;
  const char *why;
  unzFile zip = hts_unzOpen_utf8(hts_logpath(opt, "hts-cache/new.zip"));

  if (zip != NULL) {
    unzClose(zip);
    return HTS_TRUE;
  }
  if (fsize_utf8(hts_logpath(opt, "hts-cache/old.zip")) <= 0)
    return HTS_TRUE;
  hts_log_print(opt, LOG_WARNING, "Cache: damaged cache, trying to repair");
  why = cache_repair(opt, hts_logpath(opt, "hts-cache/new.zip"), &entries,
                     &bytes);
  if (why != NULL) {
    hts_log_print(opt, LOG_WARNING, "Cache: %s", why);
    return HTS_FALSE;
  }
  hts_log_print(opt, LOG_WARNING,
                "Cache: %lu bytes successfully recovered in %lu entries", bytes,
                entries);
  return HTS_TRUE;
}

/* Move the damaged generation aside, so old.* stay one consistent set.
   Returns whether damaged.txt now holds that generation's log. */
static hts_boolean cache_set_aside_damaged(httrackp *opt) {
  static const char *const names[][2] = {
      {"hts-cache/new.zip", "hts-cache/damaged.zip"},
      {"hts-cache/new.lst", "hts-cache/damaged.lst"},
      {"hts-cache/new.txt", "hts-cache/damaged.txt"}};
  char BIGSTK dst[HTS_URLMAXSIZE * 2];
  hts_boolean moved = HTS_FALSE;
  size_t i;

  for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
    const hts_boolean present = fexist_utf8(hts_logpath(opt, names[i][0]));

    strcpybuff(dst, hts_logpath(opt, names[i][1]));
    moved = present && hts_rename_over(opt, hts_logpath(opt, names[i][0]), dst);
    if (present && !moved)
      hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                    "Cache: could not set %s aside", names[i][0]);
  }
  hts_log_print(opt, LOG_WARNING,
                "Cache: the last cache is beyond repair, so the previous "
                "cache is used instead");
  /* the log is the last pair */
  return moved;
}

hts_boolean cache_may_hold_host(cache_back *cache, const char *host) {
  struct_coucal_enum e;
  coucal_item *item;

  if (cache->hashtable == NULL || coucal_nitems(cache->hashtable) == 0)
    return HTS_TRUE;
  e = coucal_enum_new(cache->hashtable);
  while ((item = coucal_enum_next(&e)) != NULL) {
    /* a key is adr then fil, and fil starts with '/' */
    const char *const id = jump_identification_const((const char *) item->name);

    if (hts_span_eq_ci(hts_span_at(id, strcspn(id, "/")), hts_span_of(host)))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

typedef struct cache_index_walk {
  httrackp *opt;
  coucal hashtable;
} cache_index_walk;

static void cache_index_entry(void *arg, const char *name, intptr_t pos) {
  coucal_add(((cache_index_walk *) arg)->hashtable, name, pos);
}

static void cache_index_bad(void *arg, const char *what, int entry) {
  hts_log_print(((cache_index_walk *) arg)->opt, LOG_WARNING, "%s #%d", what,
                entry);
}

// Initialisation du cache: créer nouveau, renomer ancien, charger..
void cache_init(cache_back * cache, httrackp * opt) {
  hts_boolean keep_old = HTS_FALSE;

  // ---
  // utilisation du cache: renommer ancien éventuel et charger index
  hts_log_print(opt, LOG_DEBUG, "Cache: enabled=%d, base=%s, ro=%d",
                (int) opt->cache, hts_logpath(opt, "hts-cache/"),
                (int) cache->ro);
  if (opt->cache) {
    if (!cache->ro) {
#ifdef _WIN32
      /* Windows mkdir takes no mode; use the UTF-8 wrapper for #630. */
      MKDIR(hts_logpath(opt, "hts-cache"));
#else
      /* keep the cache dir 0700, not MKDIR's 0755. */
      mkdir(hts_logpath(opt, "hts-cache"), HTS_PROTECT_FOLDER);
#endif
      /* A previous cache exists: rename it. */
      if (fexist_utf8(hts_logpath(opt, "hts-cache/new.zip"))) {
        if (!cache_new_generation_usable(opt)) {
          keep_old = HTS_TRUE;
          /* the damaged run may have saved another URL under an old file,
             and an older run's damaged.txt does not tell which */
          if (!cache_set_aside_damaged(opt) ||
              !reconcile_drop_taken(opt, HTS_TRUE))
            hts_log_print(opt, LOG_WARNING,
                          "Cache: could not check the previous cache against "
                          "the last run's files, some old entries may name "
                          "files that run replaced");
        } else if (!hts_rename_over(opt, hts_logpath(opt, "hts-cache/new.zip"),
                                    hts_logpath(opt, "hts-cache/old.zip"))) {
          hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                        "Cache: error while moving previous cache");
        } else {
          hts_log_print(opt, LOG_DEBUG, "Cache: rotated new.zip to old.zip");
        }
      }
    } else {
      hts_log_print(opt, LOG_DEBUG, "Cache: no cache found");
    }
    hts_log_print(opt, LOG_DEBUG, "Cache: size %d",
                  (int) fsize_utf8(hts_logpath(opt, "hts-cache/old.zip")));

    // charger index cache précédent
    if ((!cache->ro && fsize_utf8(hts_logpath(opt, "hts-cache/old.zip")) > 0) ||
        (cache->ro && fsize_utf8(hts_logpath(opt, "hts-cache/new.zip")) > 0)) {
      if (!cache->ro) {
        cache->zipInput =
            hts_unzOpen_utf8(hts_logpath(opt, "hts-cache/old.zip"));
      } else {
        cache->zipInput =
            hts_unzOpen_utf8(hts_logpath(opt, "hts-cache/new.zip"));
      }

      // Corrupted ZIP file ? Try to repair!
      if (cache->zipInput == NULL && !cache->ro) {
        char *name;
        const char *why;
        unsigned long repaired = 0;
        unsigned long repairedBytes = 0;

        if (!cache->ro) {
          name = hts_logpath(opt, "hts-cache/old.zip");
        } else {
          name = hts_logpath(opt, "hts-cache/new.zip");
        }
        hts_log_print(opt, LOG_WARNING,
                      "Cache: damaged cache, trying to repair");
        why = cache_repair(opt, name, &repaired, &repairedBytes);
        if (why != NULL) {
          hts_log_print(opt, LOG_WARNING | LOG_ERRNO, "Cache: %s", why);
        } else if ((cache->zipInput = hts_unzOpen_utf8(name)) != NULL) {
          hts_log_print(
              opt, LOG_WARNING,
              "Cache: %lu bytes successfully recovered in %lu entries",
              repairedBytes, repaired);
        } else {
          hts_log_print(opt, LOG_WARNING,
                        "Cache: the repaired cache could not be reopened");
        }
      }
      // Opened ?
      if (cache->zipInput != NULL) {
        cache_index_walk walk;
        int entries;
        int zErr;

        walk.opt = opt;
        walk.hashtable = cache->hashtable;
        /* Ready directory entries */
        if ((zErr = hts_cache_walk_index((unzFile) cache->zipInput,
                                         cache_index_entry, cache_index_bad,
                                         &walk, &entries)) == Z_OK) {
          hts_log_print(opt, LOG_DEBUG, "Cache index loaded: %d entries loaded",
                        (int) entries);
          opt->is_update = 1; // flag as an update

        } else {
          char errbuf[HTS_STRERROR_SIZE];

          hts_log_print(opt, LOG_WARNING,
                        "Cache: error trying to read the cache: %s",
                        hts_get_zerror(zErr, HTS_BUF(errbuf)));
        }

      } else {
        hts_log_print(opt, LOG_WARNING,
                      "Cache: error trying to open the cache");
      }

    } else if (fsize_utf8(hts_logpath(opt, "hts-cache/old.ndx")) > 0 ||
               fsize_utf8(hts_logpath(opt, "hts-cache/new.ndx")) > 0) {
      hts_log_print(opt, LOG_ERROR,
                    "Cache: the pre-3.31 .dat/.ndx cache format is no longer "
                    "supported; ignoring it (the site will be re-crawled)");
    } else {
      hts_log_print(opt, LOG_DEBUG, "Cache: no cache found in %s",
                    hts_logpath(opt, "hts-cache/"));
    }

    if (!cache->ro) {
      // ouvrir caches actuels
      structcheck_utf8(hts_logpath(opt, "hts-cache/"));

      {
        /* owner-only before an entry names a URL: zip's "wb" keeps the mode */
        cache->zipOutput =
            hts_create_private(hts_logpath(opt, "hts-cache/new.zip"))
                ? (void *) hts_zipOpen_utf8(
                      hts_logpath(opt, "hts-cache/new.zip"), 0)
                : NULL;

        if (cache->zipOutput == NULL) {
          cache->cacheLost = HTS_TRUE;
          hts_log_print(opt, LOG_ERROR | LOG_ERRNO,
                        "cache: could not create hts-cache/new.zip");
        } else {
          // supprimer old.lst
          if (!keep_old && fexist_utf8(hts_logpath(opt, "hts-cache/old.lst")))
            UNLINK(hts_logpath(opt, "hts-cache/old.lst"));
          // renommer
          if (!keep_old && fexist_utf8(hts_logpath(opt, "hts-cache/new.lst")))
            RENAME(hts_logpath(opt, "hts-cache/new.lst"),
                   hts_logpath(opt, "hts-cache/old.lst"));
          // ouvrir
          cache->lst = FOPEN(hts_logpath(opt, "hts-cache/new.lst"), "wb");
          if (cache->lst == NULL) {
            cache->indexLost = HTS_TRUE;
            hts_log_print(opt, LOG_ERROR | LOG_ERRNO,
                          "cache: could not create hts-cache/new.lst");
          }
          strcpybuff(opt->state.strc.path, StringBuff(opt->path_html));
          opt->state.strc.lst = cache->lst;

          // supprimer old.txt
          if (!keep_old && fexist_utf8(hts_logpath(opt, "hts-cache/old.txt")))
            UNLINK(hts_logpath(opt, "hts-cache/old.txt"));
          // renommer
          if (!keep_old && fexist_utf8(hts_logpath(opt, "hts-cache/new.txt")))
            RENAME(hts_logpath(opt, "hts-cache/new.txt"),
                   hts_logpath(opt, "hts-cache/old.txt"));
          // ouvrir
          /* owner-only: it lists URLs with their passwords */
          cache->txt =
              hts_fopen_private(hts_logpath(opt, "hts-cache/new.txt"), "wb");
          if (cache->txt == NULL) {
            cache->cacheLost = HTS_TRUE;
            hts_log_print(opt, LOG_ERROR | LOG_ERRNO,
                          "cache: could not create hts-cache/new.txt");
          } else {
            fprintf(cache->txt,
                    "date\tsize'/'remotesize\tflags(request:Update,Range state:File response:Modified,Chunked,gZipped)\t");
            fprintf(cache->txt,
                    "statuscode\tstatus ('servermsg')\tMIME\tEtag|Date\tURL\tlocalfile\t(from URL)"
                    LF);
          }
        }
      }

    } else {
      cache->lst = NULL;
    }

  } else {
    hts_log_print(opt, LOG_DEBUG, "Cache: no cache enabled");
  }
}

/* Like readfile2 without the size; the path is not UTF-8. */
static char *readfile(const char *fil) { return readfile2(fil, NULL); }

/* "utf8" says "fil" is UTF-8 rather than in the system codepage. */
static char *readfile_gen(const char *fil, LLint *size, hts_boolean inmem,
                          hts_boolean utf8) {
  char *adr = NULL;
  char catbuff[CATBUFF_SIZE];
  const LLint len = utf8 ? fsize_utf8(fil) : fsize(fil);

  /* Fail closed past size_t, or malloct() would wrap short of fread()'s len.
     One stat also sets the in-memory bound, so later appends cannot pass. */
  const size_t buflen = len >= 0 && (!inmem || hts_inmem_size_fits(len))
                            ? llint_to_size_t(len)
                            : (size_t) -1;

  if (buflen != (size_t) -1) { // exists, and is addressable
    FILE *fp;

    fp = utf8 ? FOPEN(fconv(catbuff, sizeof(catbuff), fil), "rb")
              : fopen(fconv(catbuff, sizeof(catbuff), fil), "rb");
    if (fp != NULL) {           // n'existe pas (!)
      adr = (char *) malloct(buflen + 1);
      if (size != NULL)
        *size = len;
      if (adr != NULL) {
        if (buflen > 0 &&
            !hts_fread_exact(adr, buflen, fp)) { // file corrupted?
          freet(adr);
          adr = NULL;
        } else
          *(adr + buflen) = '\0';
      }
      fclose(fp);
    }
  }
  return adr;
}

/* Note: NOT utf-8 */
char *readfile2(const char *fil, LLint *size) {
  return readfile_gen(fil, size, HTS_FALSE, HTS_FALSE);
}

/* Note: utf-8 */
char *readfile2_inmem(const char *fil, LLint *size) {
  return readfile_gen(fil, size, HTS_TRUE, HTS_TRUE);
}

/* Note: utf-8 */
char *readfile_utf8(const char *fil) { return readfile2_utf8(fil, NULL); }

/* Note: utf-8 */
char *readfile2_utf8(const char *fil, LLint *size) {
  char *adr = NULL;
  char catbuff[CATBUFF_SIZE];
  const LLint len = fsize_utf8(fil);
  const size_t buflen = len >= 0 ? llint_to_size_t(len) : (size_t) -1;

  if (size != NULL)
    *size = len;
  if (buflen != (size_t) -1) { // exists, and is addressable (see readfile2)
    FILE *const fp = FOPEN(fconv(catbuff, sizeof(catbuff), fil), "rb");

    if (fp != NULL) {           // n'existe pas (!)
      adr = (char *) malloct(buflen + 1);
      if (adr != NULL) {
        if (buflen > 0 &&
            !hts_fread_exact(adr, buflen, fp)) { // file corrupted?
          freet(adr);
          adr = NULL;
        } else {
          adr[buflen] = '\0';
        }
      }
      fclose(fp);
    }
  }
  return adr;
}

/* Note: NOT utf-8 */
char *readfile_or(const char *fil, const char *defaultdata) {
  const char *realfile = fil;
  char *ret;
  char catbuff[CATBUFF_SIZE];

  if (!fexist(fil) && hts_fpath_join(HTS_BUF(catbuff), hts_rootdir(NULL), fil))
    realfile = catbuff;
  ret = readfile(realfile);
  if (ret)
    return ret;
  else {
    char *adr = malloct(strlen(defaultdata) + 1);

    if (adr) {
      strlcpybuff(adr, defaultdata, strlen(defaultdata) + 1);
      return adr;
    }
  }
  return NULL;
}

// -- cache --
