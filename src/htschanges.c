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
/* File: htschanges.c subroutines:                              */
/*       --changes: what this crawl changed vs. the previous    */
/*       mirror (hts-changes.json)                              */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htschanges.h"

#include "htscache.h"
#include "htscharset.h"
#include "htscore.h"
#include "htslib.h"
#include "htsio.h"
#include "htsmd5.h"
#include "htssafe.h"
#include "htsarrays.h"
#include "htsthread.h"
#include "htstools.h"
#include "coucal/coucal.h"
#include "md5.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DIGEST_SIZE 16

typedef struct hts_changes hts_changes;

/* One mirrored file, keyed by path because a redirect shares its save name. */
typedef struct {
  char *url;               /* absolute URL, "" for an engine-generated file */
  char *file;              /* mirror-relative path, as listed in new.lst */
  hts_boolean rewritten;   /* the crawl wrote over the local copy */
  hts_boolean not_updated; /* transfer signal: the server reported no change */
  hts_boolean existed;     /* the file was part of the previous mirror */
  hts_boolean on_disk;     /* a copy was on disk when the crawl first saw it */
  hts_boolean listed_prev; /* the previous mirror's index listed this file */
  hts_boolean has_prev;    /* prev_digest holds the previous payload's digest */
  hts_boolean has_new;     /* new_digest was taken from the payload, not disk */
  hts_boolean unfinished;  /* its last transfer failed or was cut */
  hts_boolean cut_stands;  /* a cut copy replaced the previous one */
  unsigned char prev_digest[DIGEST_SIZE];
  unsigned char new_digest[DIGEST_SIZE];
  LLint prev_size; /* -1 when unknown */
  LLint size;      /* size after the crawl, -1 when unknown */
  hts_change_bucket bucket;
  const char *reason; /* gone: why this run refused its URL, or NULL */
} changes_entry;

/* A URL of the previous mirror that this run refused. */
typedef struct {
  char *adr;
  char *fil;
  const char *reason; /* a static string, never freed */
} changes_refusal;

struct hts_changes {
  coucal index; /* mirror-relative path -> entry slot + 1 */
  coucal stale; /* mirror-relative paths kept after an error */
  TypedArray(changes_entry) entries;
  cache_back *cache;    /* the previous mirror's, not owned; NULL once closed */
  coucal refused_urls;  /* cache key -> slot in refusals */
  coucal refused_files; /* mirror-relative path -> slot in refusals */
  /* It has no cap, because it holds at most one entry per previous URL. */
  TypedArray(changes_refusal) refusals;
  hts_boolean has_index; /* the run keeps a mirror index (the cache is on) */
  hts_boolean old_index; /* the previous mirror's index was read */
  hts_boolean overflow;  /* an allocation failed; the report is partial */
  hts_boolean stopped;   /* the run stopped early; the report is partial */
  hts_boolean closed;    /* reported: late notifies are dropped, not recorded */
};

/* ------------------------------------------------------------ */
/* Accumulator                                                   */
/* ------------------------------------------------------------ */

static void changes_free(hts_changes **pchanges) {
  hts_changes *changes = *pchanges;
  size_t i;

  if (changes == NULL)
    return;
  for (i = 0; i < TypedArraySize(changes->entries); i++) {
    freet(TypedArrayNth(changes->entries, i).url);
    freet(TypedArrayNth(changes->entries, i).file);
  }
  TypedArrayFree(changes->entries);
  for (i = 0; i < TypedArraySize(changes->refusals); i++) {
    freet(TypedArrayNth(changes->refusals, i).adr);
    freet(TypedArrayNth(changes->refusals, i).fil);
  }
  TypedArrayFree(changes->refusals);
  if (changes->refused_urls != NULL)
    coucal_delete(&changes->refused_urls);
  if (changes->refused_files != NULL)
    coucal_delete(&changes->refused_files);
  if (changes->index != NULL)
    coucal_delete(&changes->index);
  if (changes->stale != NULL)
    coucal_delete(&changes->stale);
  freet(changes);
  *pchanges = NULL;
}

static hts_changes *changes_new(void) {
  hts_changes *changes = calloct(1, sizeof(*changes));

  if (changes == NULL)
    return NULL;
  changes->index = coucal_new(0);
  changes->stale = coucal_new(0);
  changes->refused_urls = coucal_new(0);
  changes->refused_files = coucal_new(0);
  if (changes->index == NULL || changes->stale == NULL ||
      changes->refused_urls == NULL || changes->refused_files == NULL)
    changes_free(&changes);
  return changes;
}

/* Slot of `file`, or -1 when it has not been recorded. */
static intptr_t changes_find(const hts_changes *changes, const char *file) {
  intptr_t slot = 0;

  // the bounds test is for the analyzer, the index holds only valid slots
  return coucal_read(changes->index, file, &slot) && slot > 0 &&
                 (size_t) slot <= TypedArraySize(changes->entries)
             ? slot - 1
             : -1;
}

/* Slot of `file`, appending a fresh entry when it is new; -1 if allocation
   failed, which flags the report partial. */
static intptr_t changes_slot(hts_changes *changes, const char *file,
                             hts_boolean *is_new) {
  intptr_t slot = 0;
  changes_entry *entry;

  *is_new = HTS_FALSE;
  if (coucal_read(changes->index, file, &slot))
    return slot - 1;

  if (!TypedArrayReserve(changes->entries, 1)) {
    changes->overflow = HTS_TRUE;
    return -1;
  }
  slot = (intptr_t) TypedArraySize(changes->entries);
  entry = &TypedArrayTail(changes->entries);
  memset(entry, 0, sizeof(*entry));
  entry->file = strdupt(file);
  entry->prev_size = -1;
  entry->size = -1;
  if (entry->file == NULL) {
    changes->overflow = HTS_TRUE;
    return -1;
  }
  TypedArraySize(changes->entries)++;
  coucal_write(changes->index, file, slot + 1);
  *is_new = HTS_TRUE;
  return slot;
}

/* MD5 of the file at `path`, HTS_FALSE if unreadable. Never call it holding
   changes_mutex. */
static hts_boolean digest_file(const char *path,
                               unsigned char digest[DIGEST_SIZE]) {
  struct MD5Context ctx;
  char BIGSTK buffer[32768];
  FILE *fp = FOPEN(path, "rb");
  size_t nread;

  if (fp == NULL)
    return HTS_FALSE;
  hts_md5_init(&ctx);
  do {
    nread = fread(buffer, 1, sizeof(buffer), fp);
    MD5Update(&ctx, (const unsigned char *) buffer, (unsigned int) nread);
  } while (nread == sizeof(buffer));
  if (ferror(fp) != 0) {
    fclose(fp);
    return HTS_FALSE;
  }
  fclose(fp);
  MD5Final(digest, &ctx);
  return HTS_TRUE;
}

static void digest_mem(hts_span data, unsigned char digest[DIGEST_SIZE]) {
  domd5mem(data, hts_buf_at((char *) digest, DIGEST_SIZE), HTS_FALSE);
}

hts_change_bucket hts_changes_classify(hts_boolean rewritten,
                                       hts_boolean existed,
                                       hts_boolean not_updated,
                                       hts_boolean have_digests,
                                       hts_boolean digests_equal) {
  if (!rewritten)
    return HTS_CHANGE_UNCHANGED; /* the crawl left the copy alone */
  if (!existed)
    return HTS_CHANGE_NEW;
  if (have_digests)
    return digests_equal ? HTS_CHANGE_UNCHANGED : HTS_CHANGE_CHANGED;
  /* No digest to compare: a server with no validators answers 200 with the
     same bytes, so this signal alone over-reports. */
  return not_updated ? HTS_CHANGE_UNCHANGED : HTS_CHANGE_CHANGED;
}

/* ------------------------------------------------------------ */
/* Engine hooks                                                  */
/* ------------------------------------------------------------ */

/* FTP transfers reach file_notify() from a thread the crawl never joins, so
   every entry point below, report and teardown included, takes this lock. */
static htsmutex changes_mutex = HTSMUTEX_INIT;

/* Store in `file` the mirror-relative key of the absolute save name `save`. */
static void changes_key(httrackp *opt, const char *save, hts_buf file) {
  hts_savename_listed(StringBuff(opt->path_html), save, file);
}

/* The live accumulator, created on first use; NULL when --changes is off or
   the report is already written. Call under the lock. */
static hts_changes *changes_get(httrackp *opt) {
  hts_changes *changes = (hts_changes *) opt->changes_state;

  if (!opt->changes)
    return NULL;
  if (changes == NULL) {
    changes = changes_new();
    opt->changes_state = changes;
  }
  return changes != NULL && !changes->closed ? changes : NULL;
}

void hts_changes_notify(httrackp *opt, const char *adr, const char *fil,
                        const char *save, hts_boolean rewritten,
                        hts_boolean not_updated) {
  hts_changes *changes;
  char BIGSTK file[HTS_URLMAXSIZE * 2];
  char BIGSTK url[HTS_URLMAXSIZE * 4 + 8]; /* holds adr + fil + a scheme */
  unsigned char prev_digest[DIGEST_SIZE];
  hts_boolean has_prev = HTS_FALSE;
  hts_boolean is_new = HTS_FALSE;
  intptr_t slot = -1;
  LLint prev_size;

  if (!opt->changes)
    return;
  /* Engine-generated scaffolding (the top index) carries no URL and is not a
     mirrored resource. */
  if (save == NULL || !strnotempty(save) || adr == NULL || fil == NULL ||
      (!strnotempty(adr) && !strnotempty(fil)))
    return;

  changes_key(opt, save, HTS_BUF(file));

  hts_mutexlock(&changes_mutex);
  changes = changes_get(opt);
  if (changes != NULL) {
    slot = changes_slot(changes, file, &is_new);
    if (slot >= 0 && !is_new) {
      changes_entry *const entry = &TypedArrayAt(changes->entries, slot);

      /* Keep the first sample, because only it saw the pre-run copy. */
      entry->rewritten = entry->rewritten || rewritten;
      /* a retry writes the file again */
      if (rewritten) {
        entry->unfinished = HTS_FALSE;
        entry->cut_stands = HTS_FALSE;
      }
    }
  }
  hts_mutexrelease(&changes_mutex);
  if (slot < 0 || !is_new)
    return;

  url[0] = '\0';
  if (!link_has_authority(adr))
    strlcatbuff(url, "http://", sizeof(url));
  strlcatbuff(url, adr, sizeof(url));
  strlcatbuff(url, fil, sizeof(url));

  /* Hash unlocked, because a large file would stall every other connection. */
  prev_size = fsize_utf8(save);
  if (prev_size >= 0 && rewritten)
    has_prev = digest_file(save, prev_digest);

  hts_mutexlock(&changes_mutex);
  changes = changes_get(opt);
  /* Append-only entries keep the slot index stable, but the array moves. */
  if (changes != NULL && (size_t) slot < TypedArraySize(changes->entries)) {
    changes_entry *const entry = &TypedArrayNth(changes->entries, slot);

    entry->url = strdupt(url);
    if (entry->url == NULL)
      changes->overflow = HTS_TRUE;
    entry->rewritten = entry->rewritten || rewritten;
    entry->not_updated = not_updated;
    entry->prev_size = prev_size;
    entry->on_disk = prev_size >= 0;
    /* hts_changes_html() compares payloads, and its digests win. */
    if (has_prev && !entry->has_new) {
      entry->has_prev = HTS_TRUE;
      memcpy(entry->prev_digest, prev_digest, DIGEST_SIZE);
    }
  }
  hts_mutexrelease(&changes_mutex);
}

void hts_changes_html(httrackp *opt, cache_back *cache, const htsblk *r,
                      const char *adr, const char *fil, const char *save) {
  hts_changes *changes;
  char BIGSTK file[HTS_URLMAXSIZE * 2];
  char BIGSTK location[HTS_URLMAXSIZE * 2];
  unsigned char new_digest[DIGEST_SIZE];
  unsigned char prev_digest[DIGEST_SIZE];
  hts_boolean has_prev = HTS_FALSE;
  intptr_t slot;
  htsblk prev;

  if (!opt->changes)
    return;
  if (r->adr == NULL || r->size < 0 || save == NULL || !strnotempty(save))
    return;

  /* The page on disk has rewritten links, so compare against the cache. */
  digest_mem(hts_blk_body(r), new_digest);
  prev = cache_read_ro(opt, cache, adr, fil, "", HTS_BUF(location));
  if (HTTP_IS_OK(prev.statuscode) && prev.adr != NULL && prev.size >= 0) {
    digest_mem(hts_blk_body(&prev), prev_digest);
    has_prev = HTS_TRUE;
  }
  freet(prev.adr);

  /* Lock only now, because cache_read_ro() can move the entries array. */
  hts_mutexlock(&changes_mutex);
  changes = changes_get(opt);
  /* file_notify() records the entry; this call only refines it. */
  if (changes != NULL) {
    changes_key(opt, save, HTS_BUF(file));
    slot = changes_find(changes, file);
    if (slot >= 0) {
      changes_entry *const entry = &TypedArrayNth(changes->entries, slot);

      entry->has_new = HTS_TRUE;
      memcpy(entry->new_digest, new_digest, DIGEST_SIZE);
      entry->has_prev = has_prev;
      if (has_prev)
        memcpy(entry->prev_digest, prev_digest, DIGEST_SIZE);
    }
  }
  hts_mutexrelease(&changes_mutex);
}

/* Set the URL and the refusal reason of `entry`, the previous mirror's `file`.
   The URL stays empty when this run did not refuse it. */
static void changes_gone_url(const hts_changes *changes, const char *file,
                             changes_entry *entry) {
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  intptr_t refusal;

  url[0] = '\0';
  if (coucal_read(changes->refused_files, file, &refusal)) {
    const changes_refusal *const r =
        &TypedArrayAt(changes->refusals, (size_t) refusal);

    hts_link_url_nologin(r->adr, r->fil, HTS_BUF(url));
    entry->reason = r->reason;
  }
  entry->url = strdupt(url);
}

void hts_changes_dropped(httrackp *opt, const char *file, hts_boolean kept) {
  hts_changes *changes;
  hts_boolean is_new;
  intptr_t slot;

  if (!opt->changes || file == NULL || !strnotempty(file))
    return;
  hts_mutexlock(&changes_mutex);
  changes = changes_get(opt);
  if (changes != NULL) {
    slot = changes_slot(changes, file, &is_new);
    if (slot >= 0 && is_new) {
      changes_entry *const entry = &TypedArrayNth(changes->entries, slot);

      entry->listed_prev = HTS_TRUE;
      changes_gone_url(changes, file, entry);
      /* A copy kept with no answer reads as unchanged. */
      if (!kept)
        entry->bucket = HTS_CHANGE_GONE;
    }
  }
  hts_mutexrelease(&changes_mutex);
}

void hts_changes_stale(httrackp *opt, const char *save) {
  hts_changes *changes;
  char BIGSTK file[HTS_URLMAXSIZE * 2];

  if (!opt->changes || save == NULL || !strnotempty(save))
    return;
  changes_key(opt, save, HTS_BUF(file));
  hts_mutexlock(&changes_mutex);
  changes = changes_get(opt);
  if (changes != NULL)
    coucal_write(changes->stale, file, 1);
  hts_mutexrelease(&changes_mutex);
}

/* Mark the entry of `save` unfinished, and with `cut_stands` note that the
   cut copy replaced the previous one. */
static void changes_mark_unfinished(httrackp *opt, const char *save,
                                    hts_boolean cut_stands) {
  hts_changes *changes;
  char BIGSTK file[HTS_URLMAXSIZE * 2];
  intptr_t slot;

  if (!opt->changes || save == NULL || !strnotempty(save))
    return;
  changes_key(opt, save, HTS_BUF(file));
  hts_mutexlock(&changes_mutex);
  changes = changes_get(opt);
  if (changes != NULL && (slot = changes_find(changes, file)) >= 0) {
    changes_entry *const entry = &TypedArrayNth(changes->entries, slot);

    entry->unfinished = HTS_TRUE;
    entry->cut_stands = entry->cut_stands || cut_stands;
  }
  hts_mutexrelease(&changes_mutex);
}

void hts_changes_unfinished(httrackp *opt, const char *save) {
  changes_mark_unfinished(opt, save, HTS_FALSE);
}

void hts_changes_cut(httrackp *opt, const char *save) {
  changes_mark_unfinished(opt, save, HTS_TRUE);
}

void hts_changes_previous(httrackp *opt, const char *file) {
  hts_changes *changes;
  intptr_t slot;

  if (!opt->changes || file == NULL)
    return;
  hts_mutexlock(&changes_mutex);
  changes = changes_get(opt);
  if (changes != NULL) {
    changes->has_index = HTS_TRUE;
    changes->old_index = HTS_TRUE;
    slot = changes_find(changes, file);
    if (slot >= 0)
      TypedArrayNth(changes->entries, slot).listed_prev = HTS_TRUE;
  }
  hts_mutexrelease(&changes_mutex);
}

void hts_changes_previous_cache(httrackp *opt, cache_back *cache) {
  hts_changes *changes;

  if (!opt->changes)
    return;
  hts_mutexlock(&changes_mutex);
  changes = changes_get(opt);
  if (changes != NULL)
    changes->cache = cache;
  hts_mutexrelease(&changes_mutex);
}

void hts_changes_refused(httrackp *opt, const char *adr, const char *fil,
                         const char *reason) {
  hts_changes *changes;
  char BIGSTK key[CACHE_KEY_SIZE];

  if (!opt->changes || adr == NULL || fil == NULL ||
      !cache_url_key(HTS_BUF(key), adr, fil))
    return;
  hts_mutexlock(&changes_mutex);
  changes = changes_get(opt);
  /* only a URL the previous mirror holds can leave a file gone */
  if (changes != NULL && changes->cache != NULL &&
      changes->cache->hashtable != NULL &&
      coucal_exists(changes->cache->hashtable, key) &&
      !coucal_exists(changes->refused_urls, key)) {
    changes_refusal r;

    r.adr = strdupt(adr);
    r.fil = strdupt(fil);
    r.reason = reason;
    if (r.adr == NULL || r.fil == NULL ||
        !TypedArrayPush(changes->refusals, r)) {
      freet(r.adr);
      freet(r.fil);
    } else {
      coucal_write(changes->refused_urls, key,
                   (intptr_t) TypedArraySize(changes->refusals) - 1);
    }
  }
  hts_mutexrelease(&changes_mutex);
}

void hts_changes_index_refusals(httrackp *opt) {
  hts_changes *changes;
  size_t i;

  if (!opt->changes)
    return;
  hts_mutexlock(&changes_mutex);
  changes = changes_get(opt);
  for (i = 0; changes != NULL && changes->cache != NULL &&
              i < TypedArraySize(changes->refusals);
       i++) {
    const changes_refusal *const r = &TypedArrayNth(changes->refusals, i);
    char BIGSTK save[HTS_URLMAXSIZE * 2];
    char BIGSTK file[HTS_URLMAXSIZE * 2];

    save[0] = '\0';
    /* The block is unused because only the save name matters here. */
    (void) cache_readex(opt, changes->cache, r->adr, r->fil, NULL,
                        hts_buf_none(), HTS_BUF(save), HTS_TRUE);
    if (save[0] == '\0')
      continue;
    changes_key(opt, save, HTS_BUF(file));
    coucal_write(changes->refused_files, file, (intptr_t) i);
  }
  hts_mutexrelease(&changes_mutex);
}

void hts_changes_indexed(httrackp *opt) {
  hts_changes *changes;

  if (!opt->changes)
    return;
  hts_mutexlock(&changes_mutex);
  changes = changes_get(opt);
  if (changes != NULL)
    changes->has_index = HTS_TRUE;
  hts_mutexrelease(&changes_mutex);
}

/* ------------------------------------------------------------ */
/* Report                                                        */
/* ------------------------------------------------------------ */

/* Assign each entry its final bucket from the bytes now on disk. */
static void changes_resolve(hts_changes *changes, httrackp *opt) {
  char catbuff[CATBUFF_SIZE];
  size_t i;

  for (i = 0; i < TypedArraySize(changes->entries); i++) {
    changes_entry *const entry = &TypedArrayNth(changes->entries, i);
    const char *path;
    unsigned char digest[DIGEST_SIZE];
    hts_boolean have_digests = HTS_FALSE;
    hts_boolean digests_equal = HTS_FALSE;

    if (entry->bucket == HTS_CHANGE_GONE)
      continue;

    /* The previous index decides what existed, because a failed attempt's
       partial is on disk but was never mirrored. */
    entry->existed = changes->old_index ? entry->listed_prev : entry->on_disk;
    /* a saved name too long to join reads as missing */
    path = hts_fpath_join(HTS_BUF(catbuff), StringBuff(opt->path_html),
                          entry->file)
               ? catbuff
               : "";
    entry->size = fsize_utf8(path);
    if (coucal_exists(changes->stale, entry->file)) {
      entry->bucket = HTS_CHANGE_STALE;
      continue;
    }
    /* A failed transfer leaves the previous copy, or nothing worth listing. */
    if (entry->unfinished) {
      entry->size = entry->prev_size;
      entry->bucket = HTS_CHANGE_UNCHANGED;
      continue;
    }
    if (entry->rewritten && entry->existed) {
      /* The size shortcut holds only for on-disk digests, because a parsed
         page's size moves with its links. */
      if (!entry->has_new && entry->size >= 0 && entry->prev_size >= 0 &&
          entry->size != entry->prev_size) {
        have_digests = HTS_TRUE; /* different lengths: no need to hash */
        digests_equal = HTS_FALSE;
      } else if (entry->has_prev &&
                 (entry->has_new
                      ? (memcpy(digest, entry->new_digest, DIGEST_SIZE), 1)
                      : digest_file(path, digest))) {
        have_digests = HTS_TRUE;
        digests_equal = memcmp(digest, entry->prev_digest, DIGEST_SIZE) == 0
                            ? HTS_TRUE
                            : HTS_FALSE;
      }
    }
    entry->bucket =
        hts_changes_classify(entry->rewritten, entry->existed,
                             entry->not_updated, have_digests, digests_equal);
  }
}

static const char *const bucket_names[HTS_CHANGE_BUCKETS] = {
    "new", "changed", "unchanged", "gone", "stale"};

/* Is `entry` left out, because its transfer failed with no previous copy? */
static hts_boolean changes_omitted(const changes_entry *entry) {
  return entry->unfinished && (!entry->existed || entry->cut_stands);
}

/* Count the reported entries of each bucket, and return their total. */
static size_t changes_count(const hts_changes *changes,
                            size_t counts[HTS_CHANGE_BUCKETS]) {
  size_t i, total = 0;

  memset(counts, 0, HTS_CHANGE_BUCKETS * sizeof(counts[0]));
  for (i = 0; i < TypedArraySize(changes->entries); i++) {
    const changes_entry *const entry = &TypedArrayNth(changes->entries, i);

    if (!changes_omitted(entry)) {
      counts[entry->bucket]++;
      total++;
    }
  }
  return total;
}

/* Serialize the report. Call under changes_mutex. */
static void changes_serialize(httrackp *opt, String *out) {
  hts_changes *const changes = (hts_changes *) opt->changes_state;
  size_t counts[HTS_CHANGE_BUCKETS];
  char date[32];
  char scratch[64];
  hts_change_bucket bucket;
  size_t i;

  StringClear(*out);
  if (changes == NULL)
    return;
  changes_resolve(changes, opt);
  (void) changes_count(changes, counts);

  hts_now_iso8601(date);
  StringCat(*out, "{\n  \"schema\": ");
  snprintf(scratch, sizeof(scratch), "%d", HTS_CHANGES_SCHEMA);
  StringCat(*out, scratch);
  StringCat(*out, ",\n  \"generator\": ");
  hts_json_string(out, "HTTrack Website Copier/" HTTRACK_VERSION);
  StringCat(*out, ",\n  \"date\": ");
  hts_json_string(out, date);
  StringCat(*out, ",\n  \"first_crawl\": ");
  StringCat(*out, !changes->has_index
                      ? "null"
                      : (changes->old_index ? "false" : "true"));
  StringCat(*out, ",\n  \"partial\": ");
  StringCat(*out, changes->overflow || changes->stopped ? "true" : "false");
  StringCat(*out, ",\n  \"purged\": ");
  /* a held-back or skipped purge deleted nothing */
  StringCat(*out, opt->delete_old && !opt->links_unqueued && !changes->stopped
                      ? "true"
                      : "false");

  StringCat(*out, ",\n  \"counts\": {");
  for (bucket = 0; bucket < HTS_CHANGE_BUCKETS; bucket++) {
    StringCat(*out, bucket != 0 ? ", " : " ");
    hts_json_string(out, bucket_names[bucket]);
    snprintf(scratch, sizeof(scratch), ": %d", (int) counts[bucket]);
    StringCat(*out, scratch);
  }
  StringCat(*out, " }");

  for (bucket = 0; bucket < HTS_CHANGE_BUCKETS; bucket++) {
    hts_boolean first = HTS_TRUE;

    StringCat(*out, ",\n  ");
    hts_json_string(out, bucket_names[bucket]);
    StringCat(*out, ": [");
    for (i = 0; i < TypedArraySize(changes->entries); i++) {
      const changes_entry *const entry = &TypedArrayNth(changes->entries, i);

      if (entry->bucket != bucket || changes_omitted(entry))
        continue;
      StringCat(*out, first ? "\n    { \"url\": " : ",\n    { \"url\": ");
      first = HTS_FALSE;
      hts_json_string(out, entry->url != NULL ? entry->url : "");
      StringCat(*out, ", \"file\": ");
      hts_json_string(out, entry->file);
      if (entry->size >= 0) {
        snprintf(scratch, sizeof(scratch), ", \"size\": " LLintP,
                 (LLint) entry->size);
        StringCat(*out, scratch);
      }
      if (bucket == HTS_CHANGE_GONE) {
        StringCat(*out, ", \"reason\": ");
        hts_json_string(out,
                        entry->reason != NULL ? entry->reason : "not_linked");
      }
      if (bucket == HTS_CHANGE_CHANGED && entry->prev_size >= 0) {
        snprintf(scratch, sizeof(scratch), ", \"previous_size\": " LLintP,
                 (LLint) entry->prev_size);
        StringCat(*out, scratch);
      }
      StringCat(*out, " }");
    }
    StringCat(*out, first ? "]" : "\n  ]");
  }
  StringCat(*out, "\n}\n");
}

void hts_changes_report(httrackp *opt, String *out) {
  hts_mutexlock(&changes_mutex);
  changes_serialize(opt, out);
  hts_mutexrelease(&changes_mutex);
}

hts_boolean hts_changes_close_opt(httrackp *opt) {
  char BIGSTK path[HTS_URLMAXSIZE * 2];
  char BIGSTK tmp[HTS_URLMAXSIZE * 2];
  String report = STRING_EMPTY;
  size_t counts[HTS_CHANGE_BUCKETS];
  size_t total;
  hts_boolean has_index, old_index, written;

  hts_mutexlock(&changes_mutex);
  {
    /* An empty crawl still replaces the previous run's report. */
    hts_changes *const changes = changes_get(opt);

    if (changes == NULL) {
      hts_mutexrelease(&changes_mutex);
      return HTS_TRUE;
    }
    changes_serialize(opt, &report);
    total = changes_count(changes, counts);
    has_index = changes->has_index;
    old_index = changes->old_index;
    /* Sticky: whatever the crawl's stragglers do next is not in this report. */
    changes->closed = HTS_TRUE;
    changes->cache = NULL;
  }
  hts_mutexrelease(&changes_mutex);

  /* a reader, and a run that cannot write, keep the previous report */
  written =
      hts_fpath_join(HTS_BUF(path), StringBuff(opt->path_log),
                     HTS_CHANGES_FILE) &&
      hts_fpath_join(HTS_BUF(tmp), StringBuff(opt->path_log),
                     HTS_CHANGES_FILE ".tmp") &&
      hts_write_over(opt, tmp, path,
                     hts_span_at(StringBuff(report), StringLength(report)));
  if (!written)
    hts_log_print(opt, LOG_ERROR | LOG_ERRNO,
                  "could not write the change report %s", HTS_CHANGES_FILE);

  if (!has_index) {
    hts_log_print(opt, LOG_NOTICE,
                  "Change report: no mirror index (the cache is off), %d files "
                  "mirrored, deletions not detected (%s)",
                  (int) total, HTS_CHANGES_FILE);
  } else if (!old_index) {
    hts_log_print(opt, LOG_NOTICE,
                  "Change report: first crawl, %d files mirrored, nothing to "
                  "compare against (%s)",
                  (int) total, HTS_CHANGES_FILE);
  } else {
    char stale[64];

    stale[0] = '\0';
    if (counts[HTS_CHANGE_STALE] != 0)
      snprintf(stale, sizeof(stale), ", %d stale",
               (int) counts[HTS_CHANGE_STALE]);
    hts_log_print(opt, LOG_NOTICE,
                  "Change report: %d new, %d changed, %d unchanged, %d gone%s "
                  "(%s)",
                  (int) counts[HTS_CHANGE_NEW],
                  (int) counts[HTS_CHANGE_CHANGED],
                  (int) counts[HTS_CHANGE_UNCHANGED],
                  (int) counts[HTS_CHANGE_GONE], stale, HTS_CHANGES_FILE);
  }

  StringFree(report);
  return written;
}

void hts_changes_partial(httrackp *opt) {
  hts_changes *changes;

  if (!opt->changes)
    return;
  hts_mutexlock(&changes_mutex);
  changes = changes_get(opt);
  if (changes != NULL)
    changes->stopped = HTS_TRUE;
  hts_mutexrelease(&changes_mutex);
}

void hts_changes_free_opt(httrackp *opt) {
  hts_changes *changes;

  hts_mutexlock(&changes_mutex);
  changes = (hts_changes *) opt->changes_state;
  changes_free(&changes);
  opt->changes_state = NULL;
  hts_mutexrelease(&changes_mutex);
}
