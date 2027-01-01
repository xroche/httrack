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
/* File: ZIP and ARC cache entry fields, shared by engine and proxytrack */
/* Author: Xavier Roche                                          */
/* ------------------------------------------------------------ */

#ifndef HTSCACHECODEC_DEFH
#define HTSCACHECODEC_DEFH

/* No engine header here: proxytrack and the fuzzers build it without one. The
   readers expand CACHE_ENTRYNAME_SIZE from the caller's. */
#include "htsglobal.h"
#include "htsctype.h"
#include "htssafe.h"
#include "htsbuf.h"
#include "htsurlport.h"
#include "htsdate.h"
#include "minizip/zip.h"
#include "minizip/unzip.h"

#include <stdint.h>
#include <string.h>
#include <time.h>

/* Remote-controlled values (ETag, Location, the URL) can together outgrow the
   block, and a clipped field reads back as a valid shorter one, so one that
   does not fit is dropped whole and counted. A value holding CR or LF would
   forge the fields after it, so it is dropped too. `headers` must be an array.
 */
#define ZIP_FIELD_STRING(headers, headersSize, dropped, field, value)          \
  do {                                                                         \
    if ((value) != NULL && (value)[0] != '\0' &&                               \
        (strpbrk(value, "\r\n") != NULL ||                                     \
         !slcatprintfbuff(headers, sizeof(headers), &(headersSize),            \
                          "%s: %s\r\n", field, value))) {                      \
      (dropped)++;                                                             \
    }                                                                          \
  } while (0)
#define ZIP_FIELD_INT(headers, headersSize, dropped, field, value)             \
  do {                                                                         \
    if ((value) != 0 &&                                                        \
        !slcatprintfbuff(headers, sizeof(headers), &(headersSize),             \
                         "%s: " LLintP "\r\n", field, (LLint) (value))) {      \
      (dropped)++;                                                             \
    }                                                                          \
  } while (0)
#define ZIP_FIELD_INT_FORCE(headers, headersSize, dropped, field, value)       \
  do {                                                                         \
    if (!slcatprintfbuff(headers, sizeof(headers), &(headersSize),             \
                         "%s: " LLintP "\r\n", field, (LLint) (value))) {      \
      (dropped)++;                                                             \
    }                                                                          \
  } while (0)

/* Copy the line at p, without its CRs, into line and return where the next
   one starts. Stops at end or a NUL. A line too long for line is consumed
   whole, so its tail never reads as another line, and *cut is set. */
static HTS_UNUSED const char *hts_cache_line(const char *p, const char *end,
                                             hts_buf line, hts_boolean *cut) {
  size_t used = 0;

  *cut = HTS_FALSE;
  for (; p < end && *p != '\0' && *p != '\n'; p++) {
    if (*p == '\r') {
      continue;
    } else if (used < line.size - 1) {
      line.p[used++] = *p;
    } else {
      *cut = HTS_TRUE;
    }
  }
  line.p[used] = '\0';
  return p < end && *p == '\n' ? p + 1 : p;
}

typedef enum hts_cache_field_kind {
  HTS_CACHE_FIELD_INT,    /* dest is an int */
  HTS_CACHE_FIELD_LLINT,  /* dest is an LLint */
  HTS_CACHE_FIELD_STRING, /* dest is a char[dest_size], clipped to it */
  HTS_CACHE_FIELD_SKIP    /* consumed, dest unused */
} hts_cache_field_kind;

typedef struct hts_cache_field {
  const char *name;
  hts_cache_field_kind kind;
  void *dest;
  size_t dest_size;
} hts_cache_field;

/* Store value into the field called name, matched case-insensitively.
   HTS_FALSE when no field has that name. */
static HTS_UNUSED HTS_CHECK_RESULT hts_boolean
hts_cache_store_field(const hts_cache_field *fields, size_t count,
                      const char *name, const char *value) {
  size_t i;

  for (i = 0; i < count && !hts_streq_ci(name, fields[i].name); i++) {
  }
  if (i == count) {
    return HTS_FALSE;
  } else if (fields[i].kind == HTS_CACHE_FIELD_INT) {
    int intval = 0;

    sscanf(value, "%d", &intval);
    *(int *) fields[i].dest = intval;
  } else if (fields[i].kind == HTS_CACHE_FIELD_LLINT) {
    LLint intval = 0;

    sscanf(value, LLintP, &intval);
    *(LLint *) fields[i].dest = intval;
  } else if (fields[i].kind == HTS_CACHE_FIELD_STRING) {
    /* a corrupt cache can carry a field wider than ours; clipping keeps the
       entry, where aborting would take the crawl down */
    (void) strclipbuff((char *) fields[i].dest, fields[i].dest_size, value);
  }
  return HTS_TRUE;
}

/* A response header that keeps a served copy confined, so that a browser does
   not run it as a page of its site. */
typedef struct hts_cache_confine {
  const char *reply;    /* name on the wire */
  const char *field;    /* name in a cache entry */
  const char *stand_in; /* stored when the value cannot be kept whole */
  unsigned id;          /* below HTS_CACHE_CONFINES */
} hts_cache_confine;

#define HTS_CACHE_CONFINES 3

/* A confining line may fill an entry's header block, its NUL included. */
#define HTS_CACHE_CONFINE_LINE_SIZE 8192 /* CACHE_HEADERS_SIZE */

/* The confining header called NAME on the wire, or in a cache entry when
   FIELD. NULL when NAME is not one. */
static HTS_UNUSED HTS_CHECK_RESULT const hts_cache_confine *
hts_cache_confine_find(hts_span name, hts_boolean field) {
  static const hts_cache_confine confines[] = {
      /* an opaque origin, as WebHTTrack serves a mirror */
      {"Content-Security-Policy", "Content-Security-Policy",
       "sandbox allow-scripts allow-forms allow-popups allow-downloads", 0},
      {"X-Content-Type-Options", "X-Content-Type-Options", "nosniff", 1},
      /* the Content-Disposition field holds the bare file name */
      {"Content-Disposition", "X-Content-Disposition", "attachment", 2},
  };
  size_t i;

  for (i = 0; i < sizeof(confines) / sizeof(confines[0]); i++) {
    if (hts_span_eq_ci(
            name, hts_span_of(field ? confines[i].field : confines[i].reply))) {
      return &confines[i];
    }
  }
  return NULL;
}

/* Receives a header line no field names; may be NULL. */
typedef void (*hts_cache_field_other)(void *arg, const char *name,
                                      const char *value);

/* Read the header block of one ZIP cache entry into fields.
   Returns HTS_FALSE on a NUL, which writers never store. */
/* The longest stored line is "Location: " plus a full-capacity URL, and a
   shorter buffer truncates it into a valid-looking wrong target. */
#define HTS_CACHE_LINE_SIZE (HTS_LOCATION_SIZE + 32)

static HTS_UNUSED HTS_CHECK_RESULT hts_boolean
hts_cache_read_fields(hts_span block, const hts_cache_field *fields,
                      size_t count, hts_cache_field_other other, void *arg) {
  const char *p = block.p;
  const char *const end = block.p + block.len;
  char BIGSTK line[HTS_CACHE_CONFINE_LINE_SIZE];

  if (hts_span_find(block, '\0') < block.len) {
    return HTS_FALSE;
  }
  while (p < end) {
    hts_boolean cut;
    char *value;
    size_t len;

    p = hts_cache_line(p, end, HTS_BUF(line), &cut);
    if (line[0] == '\0') {
      break;
    }
    len = strlen(line);
    /* no line we write is this long, so a cut one is foreign or damaged and
       its prefix would parse as a wrong value */
    value = cut ? NULL : strchr(line, ':');
    if (value == NULL || value == line) {
      continue;
    }
    *value++ = '\0';
    /* only a confining line may outgrow the line cap of the other fields */
    if (len >= HTS_CACHE_LINE_SIZE &&
        hts_cache_confine_find(hts_span_of(line), HTS_TRUE) == NULL) {
      continue;
    }
    if (*value == ' ' || *value == '\t') {
      value++;
    }
    if (!hts_cache_store_field(fields, count, line, value) && other != NULL) {
      other(arg, line, value);
    }
  }
  return HTS_TRUE;
}

/* Room for the stand-in lines of the pending types not done yet. */
static HTS_UNUSED size_t hts_cache_confine_need(
    const hts_cache_confine *const *pending, const hts_boolean *done) {
  size_t need = 0;
  unsigned i;

  for (i = 0; i < HTS_CACHE_CONFINES; i++) {
    if (pending[i] != NULL && !done[i]) {
      need += strlen(pending[i]->field) + strlen(pending[i]->stand_in) + 4;
    }
  }
  return need;
}

/* Returns the confining types that block carries, one bit per id. */
static HTS_UNUSED unsigned hts_cache_confines_in(hts_span block,
                                                 hts_boolean stored) {
  hts_header_field f;
  unsigned types = 0;

  while (hts_header_next(&block, &f)) {
    const hts_cache_confine *const c = hts_cache_confine_find(f.name, stored);

    if (c != NULL && !hts_span_empty(f.value)) {
      types |= 1u << c->id;
    }
  }
  return types;
}

/* Append the confining lines of block, a response's headers or, when stored, a
   cache entry's, leaving reserve bytes free for the lines that follow. A value
   not kept whole, or with no room, goes in as its stand-in, because part of a
   policy may confine less: room for each type's stand-in is held until the
   type's last line. Types in the skip mask are left out. Returns how many lines
   a stand-in replaced, and counts in *dropped those that did not fit at all. */
static HTS_UNUSED int hts_cache_put_confines(hts_buf headers, size_t *used,
                                             int *dropped, size_t reserve,
                                             hts_span block, hts_boolean stored,
                                             unsigned skip) {
  const hts_cache_confine *pending[HTS_CACHE_CONFINES] = {NULL};
  unsigned left[HTS_CACHE_CONFINES] = {0};
  hts_boolean done[HTS_CACHE_CONFINES] = {HTS_FALSE};
  hts_span rest = block;
  hts_header_field f;
  int replaced = 0;

  while (hts_header_next(&rest, &f)) {
    const hts_cache_confine *const c = hts_cache_confine_find(f.name, stored);

    if (c != NULL && !hts_span_empty(f.value) && (skip & (1u << c->id)) == 0) {
      pending[c->id] = c;
      left[c->id]++;
    }
  }
  rest = block;
  while (hts_header_next(&rest, &f)) {
    const hts_cache_confine *const c = hts_cache_confine_find(f.name, stored);
    hts_span look = rest;
    hts_header_field next;
    hts_boolean whole;
    size_t need, room;

    if (c == NULL || hts_span_empty(f.value) || (skip & (1u << c->id)) != 0) {
      continue;
    }
    if (--left[c->id] == 0) {
      pending[c->id] = NULL;
    }
    need = hts_cache_confine_need(pending, done);
    room = reserve < headers.size - *used ? headers.size - reserve : *used;
    whole = !hts_span_has_control(f.value, "\t") &&
            f.value.len < HTS_CACHE_CONFINE_LINE_SIZE - strlen(c->field) - 8 &&
            !(hts_header_next(&look, &next) && hts_span_empty(next.name) &&
              (hts_span_first(next.line) == ' ' ||
               hts_span_first(next.line) == '\t'));
    if (whole && need < room - *used &&
        slcatprintfbuff(headers.p, room - need, used, "%s: %.*s\r\n", c->field,
                        (int) f.value.len, f.value.p)) {
      continue;
    }
    replaced++;
    if (done[c->id]) {
      continue;
    }
    if (*used < room && slcatprintfbuff(headers.p, room, used, "%s: %s\r\n",
                                        c->field, c->stand_in)) {
      done[c->id] = HTS_TRUE;
    } else {
      (*dropped)++;
    }
  }
  return replaced;
}

/* Cut *headers, a response's header block, down to its confining lines and
   their folds, so a slot carries no more than the cache will store. An empty
   string, not NULL, says the response confined nothing. Keeps it whole when
   out of memory. */
static HTS_UNUSED void hts_cache_trim_confines(char **headers) {
  size_t size = 0, used = 0;
  char *kept = NULL;
  int pass;

  if (*headers == NULL) {
    return;
  }
  for (pass = 0; pass < 2; pass++) {
    hts_span rest = hts_span_of(*headers);
    hts_header_field f;
    hts_boolean keep = HTS_FALSE;

    while (hts_header_next(&rest, &f)) {
      if (!hts_span_empty(f.name) ||
          (hts_span_first(f.line) != ' ' && hts_span_first(f.line) != '\t')) {
        keep = hts_cache_confine_find(f.name, HTS_FALSE) != NULL;
      }
      if (keep && pass == 0) {
        size += f.line.len + 2;
      } else if (keep) {
        memcpy(kept + used, f.line.p, f.line.len);
        memcpy(kept + used + f.line.len, "\r\n", 2);
        used += f.line.len + 2;
      }
    }
    if (pass == 0) {
      kept = (char *) malloct(size + 1);
      if (kept == NULL) {
        return;
      }
    }
  }
  kept[used] = '\0';
  freet(*headers);
  *headers = kept;
}

/* Is a new.zip X-Save a pre-3.40 name that already holds root? Only a root no
   relative name can begin with can tell, unlike a folder named after a host. */
static inline HTS_UNUSED HTS_CHECK_RESULT hts_boolean
hts_cache_save_holds_root(const char *save, const char *root) {
  const size_t len = strlen(root);

  return len != 0 && !hts_path_is_relative_contained(root) &&
         strncmp(save, root, len) == 0;
}

/* Append an entry's first line to headers at *used. A message too long for
   it points at X-StatusMessage instead. Returns HTS_FALSE when the line does
   not fit. */
static inline HTS_UNUSED HTS_CHECK_RESULT hts_boolean hts_cache_status_line(
    hts_buf headers, size_t *used, int statuscode, const char *msg) {
  const char *const message = strlen(msg) < 32 ? msg : "(See X-StatusMessage)";

  return slcatprintfbuff(headers.p, headers.size, used, "HTTP/1.%c %d %s\r\n",
                         '1', statuscode, message);
}

/* Reset fi, then date it from an RFC 822 Last-Modified value when it parses. */
static inline HTS_UNUSED void hts_cache_zip_date(zip_fileinfo *fi,
                                                 const char *lastmodified) {
  memset(fi, 0, sizeof(*fi));
  if (lastmodified[0] != '\0') {
    struct tm buffer;
    const struct tm *const tm_s = convert_time_rfc822(&buffer, lastmodified);

    if (tm_s != NULL) {
      fi->tmz_date.tm_sec = (uInt) tm_s->tm_sec;
      fi->tmz_date.tm_min = (uInt) tm_s->tm_min;
      fi->tmz_date.tm_hour = (uInt) tm_s->tm_hour;
      fi->tmz_date.tm_mday = (uInt) tm_s->tm_mday;
      fi->tmz_date.tm_mon = (uInt) tm_s->tm_mon;
      fi->tmz_date.tm_year = (uInt) tm_s->tm_year;
    }
  }
}

/* Receives each indexed entry: its name without "http://", and its offset,
   negated when the data is not in the zip. */
typedef void (*hts_cache_index_entry)(void *arg, const char *name,
                                      intptr_t pos);
/* Receives a damaged entry: what is wrong, and how many entries read before. */
typedef void (*hts_cache_index_bad)(void *arg, const char *what, int entry);

/* Is "X-In-Cache: 1" among the first two lines? A NUL ends the scan. */
static HTS_UNUSED HTS_CHECK_RESULT hts_boolean
hts_cache_header_says_data_in_zip(hts_span block) {
  const char *p = block.p;
  const char *const end = block.p + block.len;
  int lines;

  for (lines = 0; lines < 2 && p < end && *p != '\0'; lines++) {
    char line[1024];
    hts_boolean cut;

    p = hts_cache_line(p, end, HTS_BUF(line), &cut);
    if (hts_starts_with_ci(line, "X-In-Cache:")) {
      return hts_streq_ci(line, "X-In-Cache: 1");
    }
  }
  return HTS_FALSE;
}

/* Walk every entry of an open ZIP cache, passing each to entry and each damaged
   one to bad. Returns unzGoToFirstFile()'s error, Z_OK when the walk ran, and
   the number of entries read through *entries. */
static HTS_UNUSED int hts_cache_walk_index(unzFile zFile,
                                           hts_cache_index_entry entry,
                                           hts_cache_index_bad bad, void *arg,
                                           int *entries) {
  char comment[128];
  char BIGSTK filename[CACHE_ENTRYNAME_SIZE];
  unz_file_info zfi;
  const int err = unzGoToFirstFile(zFile);

  *entries = 0;
  if (err != Z_OK) {
    return err;
  }
  memset(comment, 0, sizeof(comment)); // for truncated reads
  do {
    int readSizeHeader;

    filename[0] = '\0';
    comment[0] = '\0';
    memset(&zfi, 0, sizeof(zfi));
    if (unzOpenCurrentFile(zFile) != Z_OK) {
      bad(arg, "Corrupted cache entry", *entries);
      continue;
    }
    if ((readSizeHeader =
             unzGetLocalExtrafield(zFile, comment, sizeof(comment) - 2)) > 0 &&
        unzGetCurrentFileInfo(zFile, &zfi, filename, sizeof(filename) - 2, NULL,
                              0, NULL, 0) == Z_OK
        /* minizip leaves a name this long unterminated, and a clipped one
           would index as another URL's key */
        && zfi.size_filename < sizeof(filename) - 2) {
      const ZPOS64_T offset = unzGetOffset64(zFile);

      assertf((size_t) readSizeHeader < sizeof(comment));
      comment[readSizeHeader] = '\0';
      (*entries)++;
      if (offset > (ZPOS64_T) INTPTR_MAX) {
        bad(arg, "Cache entry too far in the file for this build", *entries);
      } else if (offset > 0) {
        const intptr_t pos = (intptr_t) offset;
        const char *name = filename;
        const hts_boolean in_zip = hts_cache_header_says_data_in_zip(
            hts_span_at(comment, (size_t) readSizeHeader));

        (void) !hts_skip_prefix_ci(&name, "http://");
        entry(arg, name, in_zip ? pos : -pos);
      } else {
        bad(arg, "Corrupted cache meta entry", *entries);
      }
    } else {
      bad(arg, "Corrupted cache entry", *entries);
    }
    unzCloseCurrentFile(zFile);
  } while (unzGoToNextFile(zFile) == Z_OK);
  return Z_OK;
}

/* Maps an entry name (without "http://") to its index key, built in dst when
   it differs. */
typedef const char *(*hts_cache_entry_key)(hts_buf dst, const char *name);

/* Moves zFile to the entry hts_cache_walk_index() indexed at POS. False unless
   that entry is keyed KEY, through KEYOF when not NULL, so a wrong offset never
   serves another entry. */
static HTS_UNUSED HTS_CHECK_RESULT hts_boolean hts_cache_seek_entry(
    unzFile zFile, intptr_t pos, const char *key, hts_cache_entry_key keyof) {
  char BIGSTK filename[CACHE_ENTRYNAME_SIZE];
  char BIGSTK keyed[CACHE_ENTRYNAME_SIZE];
  unz_file_info64 zfi;
  const char *name = filename;

  /* no index holds 0, and -INTPTR_MIN would overflow */
  if (pos == 0 || pos == INTPTR_MIN ||
      unzSetOffset64(zFile, (ZPOS64_T) (pos > 0 ? pos : -pos)) != UNZ_OK ||
      unzGetCurrentFileInfo64(zFile, &zfi, filename, sizeof(filename) - 2, NULL,
                              0, NULL, 0) != UNZ_OK ||
      zfi.size_filename >= sizeof(filename) - 2)
    return HTS_FALSE;
  filename[zfi.size_filename] = '\0';
  /* the walk keys names without it; most names lack it */
  (void) !hts_skip_prefix_ci(&name, "http://");
  if (keyof != NULL)
    name = keyof(HTS_BUF(keyed), name);
  return strcmp(name, key) == 0;
}

#endif
