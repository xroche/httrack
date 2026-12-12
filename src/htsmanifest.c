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
/* File: htsmanifest.c subroutines:                             */
/*       one JSON line per fetched file (--manifest)            */
/* ------------------------------------------------------------ */

#include "htsmanifest.h"

#include "htsback.h"
#include "htscharset.h"
#include "htscore.h"
#include "htsctype.h"
#include "htsencoding.h"
#include "htshash.h"
#include "htsio.h"
#include "htslib.h"
#include "htssafe.h"
#include "htsthread.h"
#include "htstools.h"
#include "htswarc.h"
#include "httrack-library.h"
#include "coucal/coucal.h"

#include <stdio.h>
#include <string.h>

/* Read at most this many bytes of a page to find its title. */
#define MANIFEST_TITLE_SCAN 65536

/* Titles are cut to this many bytes. */
#define MANIFEST_TITLE_MAX 1024

typedef struct hts_manifest {
  FILE *fp;
  hts_boolean failed; /* a write failed, so stop trying */
  coucal written;     /* URLs given a line, so a duplicate link gets none */
  coucal held;        /* lines a later entry may replace, by URL */
  coucal kept;        /* kept_answer by URL: copies kept after an error */
  coucal listed;      /* save names this run put in the mirror: 1 if written */
  coucal redirects;   /* referrer index by URL, for links that redirected */
  coucal backups;     /* where the previous copy of a save name waits */
} hts_manifest;

/* FTP threads write `listed`, so it and the state's lifetime take this lock. */
static htsmutex manifest_mutex = HTSMUTEX_INIT;

/* What the server answered for a copy kept from the previous run. */
typedef struct kept_answer {
  int status;
  char msg[80];
} kept_answer;

void hts_manifest_line(const hts_manifest_entry *e, String *out) {
  const hts_boolean has_path = e->path != NULL && e->path[0] != '\0';
  char stamp[32];
  struct tm tmv;

  StringClear(*out);
  StringCat(*out, "{\"v\":");
  {
    char num[16];

    snprintf(num, sizeof(num), "%d", HTS_MANIFEST_SCHEMA);
    StringCat(*out, num);
  }
  hts_json_field_string(out, "url", e->url);
  hts_json_field_number(out, "status", e->status);
  hts_json_field_string(out, "path", e->path);
  if (has_path)
    hts_json_field_number(out, "size", e->size);
  hts_json_field_string(out, "mime", e->mime);
  if (e->sha256 != NULL && e->sha256[0] != '\0') {
    char hash[80];

    snprintf(hash, sizeof(hash), "sha256:%s", e->sha256);
    hts_json_field_string(out, "hash", hash);
  }
  hts_json_field_string(out, "title", e->title);
  if (e->unchanged)
    StringCat(*out, ",\"unchanged\":true");
  if (e->cached)
    StringCat(*out, ",\"cached\":true");
  if (e->kept)
    StringCat(*out, ",\"kept\":true");
  if (e->partial)
    StringCat(*out, ",\"partial\":true");
  hts_json_field_string(out, "error", e->error);
  hts_json_field_string(out, "error_code", e->error_code);
  hts_json_field_string(out, "location", e->location);
  hts_json_field_string(out, "referrer", e->referrer);
  if (hts_gmtime(e->time, &tmv)) {
    strftime(stamp, sizeof(stamp), "%Y-%m-%dT%H:%M:%SZ", &tmv);
    hts_json_field_string(out, "time", stamp);
  }
  StringCat(*out, "}\n");
}

/* Is `s` at the tag `name`, ignoring case? */
static hts_boolean at_tag(hts_span s, const char *name) {
  const hts_span tag = hts_span_of(name);

  return hts_span_starts_with_ci(s, tag) &&
         (s.len == tag.len || s.p[tag.len] == '>' || s.p[tag.len] == '/' ||
          hts_isspace(s.p[tag.len]));
}

/* Skip past the first `end` in `s`, ignoring case, or to the end of `s`. */
static void skip_past(hts_span *s, const char *end) {
  const hts_span e = hts_span_of(end);

  while (s->len != 0 && !hts_span_starts_with_ci(*s, e))
    *s = hts_span_skip(*s, 1);
  *s = hts_span_skip(*s, e.len);
}

/* Skip past the next tag `name`, ignoring case, outside comments, scripts and
   styles. HTS_FALSE if there is none. */
static hts_boolean skip_to_tag(hts_span *s, const char *name) {
  for (;;) {
    const size_t lt = hts_span_find(*s, '<');

    if (lt == s->len)
      return HTS_FALSE;
    *s = hts_span_skip(*s, lt + 1);
    if (hts_span_starts_with(*s, hts_span_of("!--")))
      skip_past(s, "-->");
    else if (at_tag(*s, "script"))
      skip_past(s, "</script");
    else if (at_tag(*s, "style"))
      skip_past(s, "</style");
    else if (at_tag(*s, name))
      return HTS_TRUE;
  }
}

/* Collapse each run of blanks into one space and trim both ends, in place. */
static void collapse_blanks(char *s) {
  const char *r;
  char *w = s;

  for (r = s; *r != '\0'; r++) {
    if (!hts_isspace(*r))
      *w++ = *r;
    else if (w != s && w[-1] != ' ')
      *w++ = ' ';
  }
  if (w != s && w[-1] == ' ')
    w--;
  *w = '\0';
}

void hts_manifest_title(hts_span page, const char *charset, hts_buf title) {
  hts_span text = page;
  size_t end;
  char *raw;
  char *meta = NULL;
  char *utf8 = NULL;

  if (title.size == 0)
    return;
  title.p[0] = '\0';
  if (!skip_to_tag(&text, "title"))
    return;
  text = hts_span_skip(text, hts_span_find(text, '>') + 1);
  /* an unclosed title runs to the end of what was read */
  for (end = 0; end < text.len; end++) {
    if (text.p[end] == '<' &&
        hts_span_starts_with_ci(hts_span_skip(text, end + 1),
                                hts_span_of("/title")))
      break;
  }
  if (end > MANIFEST_TITLE_MAX * 4) {
    /* cut on a character boundary, or valid UTF-8 would fail the check below */
    end = MANIFEST_TITLE_MAX * 4;
    while (end > MANIFEST_TITLE_MAX * 4 - 3 &&
           !HTS_IS_LEADING_UTF8(text.p[end]))
      end--;
  }
  text.len = end;

  raw = malloct(text.len + 1);
  memcpy(raw, text.p, text.len);
  raw[text.len] = '\0';

  if (charset == NULL || charset[0] == '\0') {
    meta = hts_getCharsetFromMeta(page);
    charset = meta;
  }
  if (charset != NULL && charset[0] != '\0') {
    if (!hts_isCharsetUTF8(charset))
      utf8 = hts_convertStringToUTF8(raw, text.len, charset);
  } else if (!hts_isStringUTF8(hts_span_at(raw, text.len))) {
    /* undeclared and not UTF-8: the HTML default */
    utf8 = hts_convertStringToUTF8(raw, text.len, "windows-1252");
  }
  if (utf8 != NULL) {
    freet(raw);
    raw = utf8;
  }
  freet(meta);
  /* the decoded text is never longer than the source */
  (void) !hts_unescapeEntities(raw, hts_buf_at(raw, strlen(raw) + 1));
  collapse_blanks(raw);
  (void) hts_appendStringUTF8(title, raw,
                              hts_min_size(strlen(raw), MANIFEST_TITLE_MAX));
  freet(raw);
}

/* Is `mime` a page whose title is worth reading? */
static hts_boolean is_html_mime(const char *mime) {
  return hts_streq_ci(mime, "text/html") ||
         hts_streq_ci(mime, "application/xhtml+xml");
}

static void read_title(const char *path, const char *charset, hts_buf title) {
  char catbuff[CATBUFF_SIZE];
  FILE *const fp = FOPEN(fconv(catbuff, sizeof(catbuff), path), "rb");
  char *page;
  size_t n;

  title.p[0] = '\0';
  if (fp == NULL)
    return;
  page = malloct(MANIFEST_TITLE_SCAN);
  n = fread(page, 1, MANIFEST_TITLE_SCAN, fp);
  fclose(fp);
  hts_manifest_title(hts_span_at(page, n), charset, title);
  freet(page);
}

/* Return the manifest state, created on first use. */
static hts_manifest *manifest_state(httrackp *opt) {
  hts_manifest *m = (hts_manifest *) opt->manifest_state;

  if (m == NULL) {
    m = calloct(1, sizeof(*m));
    m->written = coucal_new(0);
    coucal_set_name(m->written, "manifest_written");
    m->held = coucal_new(0);
    coucal_set_name(m->held, "manifest_held");
    coucal_value_is_malloc(m->held, 1);
    m->kept = coucal_new(0);
    coucal_set_name(m->kept, "manifest_kept");
    coucal_value_is_malloc(m->kept, 1);
    m->listed = coucal_new(0);
    coucal_set_name(m->listed, "manifest_listed");
    m->redirects = coucal_new(0);
    coucal_set_name(m->redirects, "manifest_redirects");
    m->backups = coucal_new(0);
    coucal_set_name(m->backups, "manifest_backups");
    coucal_value_is_malloc(m->backups, 1);
    hts_mutexlock(&manifest_mutex);
    opt->manifest_state = m;
    hts_mutexrelease(&manifest_mutex);
  }
  return m;
}

/* Return the open manifest, or NULL when it cannot be written. */
static hts_manifest *manifest_open(httrackp *opt) {
  hts_manifest *const m = manifest_state(opt);
  char BIGSTK path[HTS_URLMAXSIZE * 2];

  if (m->fp != NULL || m->failed)
    return m->fp != NULL ? m : NULL;
  /* too long a path fails the open below, which reports it */
  if (!hts_fpath_join(HTS_BUF(path), StringBuff(opt->path_log),
                      HTS_MANIFEST_FILE))
    path[0] = '\0';
  m->fp = FOPEN(path, "wb");
  if (m->fp == NULL) {
    m->failed = HTS_TRUE;
    hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "could not write %s",
                  HTS_MANIFEST_FILE);
    return NULL;
  }
  return m;
}

static void manifest_write(httrackp *opt, hts_manifest *m, const char *line,
                           size_t len) {
  if (m->fp == NULL)
    return;
  if (!hts_fwrite_exact(line, len, m->fp) || fflush(m->fp) != 0) {
    hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "could not write %s",
                  HTS_MANIFEST_FILE);
    fclose(m->fp);
    m->fp = NULL;
    m->failed = HTS_TRUE;
  }
}

/* The strings a manifest_entry points to. */
typedef struct manifest_strings {
  char url[HTS_URLMAXSIZE * 2];
  char referrer[HTS_URLMAXSIZE * 2];
  char location[HTS_URLMAXSIZE * 2];
  char sha256[65];
  char title[MANIFEST_TITLE_MAX + 1];
} manifest_strings;

/* Fill the path of `e` from the saved file at `path`, and its size, hash and
   title from `content`, the bytes that will stand there. */
static void describe_content(httrackp *opt, const char *path,
                             const char *content, const htsblk *r,
                             hts_manifest_entry *e, manifest_strings *str) {
  const char *const root = StringBuff(opt->path_html_utf8);
  const size_t root_len = strlen(root);

  e->path = strncmp(path, root, root_len) == 0 ? path + root_len : path;
  e->size = fsize_utf8(content);
  if (hts_sha256_hex_file(content, HTS_BUF(str->sha256)))
    e->sha256 = str->sha256;
  if (is_html_mime(r->contenttype)) {
    read_title(content, r->charset, HTS_BUF(str->title));
    e->title = str->title;
  }
}

/* Fill the path, size, hash and title of `e` from the saved file at `path`. */
static void describe_file(httrackp *opt, const char *path, const htsblk *r,
                          hts_manifest_entry *e, manifest_strings *str) {
  describe_content(opt, path, path, r, e, str);
}

/* Set e->location to the absolute form of a Location header. */
static void set_location(hts_manifest_entry *e, const char *location,
                         const char *adr, const char *fil,
                         manifest_strings *str) {
  lien_adrfil BIGSTK af;

  if (location == NULL)
    return;
  if (ident_url_relatif(location, adr, fil, &af) >= 0) {
    hts_link_url_nologin(af.adr, af.fil, HTS_BUF(str->location));
    e->location = str->location;
  } else {
    e->location = location;
  }
}

/* The link of index `i`, or NULL. */
static const lien_url *link_at(httrackp *opt, int i) {
  const lien_url *const link =
      i > 0 && i < opt->lien_tot ? heap_at(opt, i) : NULL;

  return link != NULL && link->adr != NULL && link->fil != NULL ? link : NULL;
}

/* Point e->referrer at the URL of link `parent`, or at the page that linked to
   the redirect `parent` is. */
static void set_referrer(httrackp *opt, hts_manifest *m, hts_manifest_entry *e,
                         int parent, manifest_strings *str) {
  const lien_url *link = link_at(opt, parent);
  int hops;

  /* bounded, as a precedent loop is not ruled out */
  for (hops = 0; link != NULL; hops++) {
    intptr_t from;

    hts_link_url_nologin(link->adr, link->fil, HTS_BUF(str->referrer));
    if (hops == 32 || !coucal_read(m->redirects, str->referrer, &from))
      break;
    link = link_at(opt, (int) from);
  }
  if (link != NULL)
    e->referrer = str->referrer;
}

/* Write `e` now, and remember its URL so that no later line repeats it. */
static void manifest_put(httrackp *opt, hts_manifest *m,
                         const hts_manifest_entry *e) {
  String line = STRING_EMPTY;

  hts_manifest_line(e, &line);
  coucal_write(m->written, e->url, 0);
  (void) !coucal_remove(m->held, e->url); /* nothing may be held */
  manifest_write(opt, m, StringBuff(line), StringLength(line));
  StringFree(line);
}

void hts_manifest_start(httrackp *opt) {
  if (!opt->manifest)
    return;
  (void) !hts_manifest_close_opt(opt); /* the previous run's, already judged */
  (void) !manifest_open(opt); /* a failure is logged, and later lines skip */
}

void hts_manifest_kept(httrackp *opt, const char *adr, const char *fil,
                       int status, const char *msg) {
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  kept_answer *k;

  if (!opt->manifest)
    return;
  k = malloct(sizeof(*k));
  if (k == NULL)
    return;
  k->status = status;
  strclipbuff(k->msg, sizeof(k->msg), msg);
  hts_link_url_nologin(adr, fil, HTS_BUF(url));
  coucal_write_pvoid(manifest_state(opt)->kept, url, k);
}

void hts_manifest_listed(httrackp *opt, const char *save, hts_boolean wrote) {
  hts_manifest *m;

  if (!opt->manifest || save == NULL || save[0] == '\0')
    return;
  hts_mutexlock(&manifest_mutex);
  m = (hts_manifest *) opt->manifest_state;
  if (m != NULL) {
    intptr_t before = 0;

    (void) !coucal_read(m->listed, save, &before);
    coucal_write(m->listed, save, before || wrote);
  }
  hts_mutexrelease(&manifest_mutex);
}

void hts_manifest_backup(httrackp *opt, const char *save, const char *backup) {
  hts_manifest *m;

  if (!opt->manifest || save == NULL)
    return;
  hts_mutexlock(&manifest_mutex);
  m = (hts_manifest *) opt->manifest_state;
  if (m != NULL) {
    if (backup != NULL)
      coucal_write_pvoid(m->backups, save, strdupt(backup));
    else
      (void) !coucal_remove(m->backups, save); /* none may wait */
  }
  hts_mutexrelease(&manifest_mutex);
}

void hts_manifest_restored(httrackp *opt, const char *save) {
  hts_manifest *m;

  if (!opt->manifest)
    return;
  hts_mutexlock(&manifest_mutex);
  m = (hts_manifest *) opt->manifest_state;
  if (m != NULL) {
    (void) !coucal_remove(m->backups, save); /* none may wait */
    if (coucal_exists(m->listed, save))
      coucal_write(m->listed, save, 0);
  }
  hts_mutexrelease(&manifest_mutex);
}

void hts_manifest_hop(httrackp *opt, int parent, const char *adr,
                      const char *fil, const htsblk *r, const char *moved_adr,
                      const char *moved_fil) {
  hts_manifest *m;
  hts_manifest_entry e;
  manifest_strings BIGSTK str;

  if (!opt->manifest)
    return;
  m = manifest_open(opt);
  if (m == NULL)
    return;
  hts_link_url_nologin(adr, fil, HTS_BUF(str.url));
  if (coucal_exists(m->written, str.url))
    return;
  memset(&e, 0, sizeof(e));
  e.url = str.url;
  e.status = r->statuscode;
  e.error = r->msg;
  hts_link_url_nologin(moved_adr, moved_fil, HTS_BUF(str.location));
  e.location = str.location;
  set_referrer(opt, m, &e, parent, &str);
  e.time = time(NULL);
  manifest_put(opt, m, &e);
}

/* Did this run put the file at `save` in the mirror, and with `wrote`, write
   it? */
static hts_boolean listed_here(hts_manifest *m, const char *save,
                               hts_boolean wrote) {
  intptr_t written = 0;
  hts_boolean listed;

  hts_mutexlock(&manifest_mutex);
  listed = coucal_read(m->listed, save, &written) ? HTS_TRUE : HTS_FALSE;
  hts_mutexrelease(&manifest_mutex);
  return listed && (!wrote || written != 0);
}

/* Is the file at the name of link `index` its own? A redirect hands the name
   on. */
static hts_boolean names_own_file(httrackp *opt, int index,
                                  const lien_url *link) {
  return link->sav[0] != '\0' &&
         hash_read(opt->hash, link->sav, NULL, HASH_STRUCT_FILENAME) == index &&
         fexist_utf8(link->sav);
}

/* Did this run save the file of link `index`? */
static hts_boolean owns_save_name(httrackp *opt, hts_manifest *m, int index,
                                  const lien_url *link) {
  return names_own_file(opt, index, link) &&
         listed_here(m, link->sav, HTS_FALSE);
}

/* Describe the file a failed transfer of link `index` left: this run's cut
   copy, or the previous run's, which may still wait in a backup that the
   failure puts back. */
static void describe_left(httrackp *opt, hts_manifest *m, int index,
                          const lien_url *link, const htsblk *r,
                          hts_manifest_entry *e, manifest_strings *str) {
  const char *waiting;
  char *backup = NULL;

  if (!names_own_file(opt, index, link))
    return;
  hts_mutexlock(&manifest_mutex);
  waiting = (const char *) coucal_get_pvoid(m->backups, link->sav);
  if (waiting != NULL)
    backup = strdupt(waiting);
  hts_mutexrelease(&manifest_mutex);
  if (backup != NULL && fexist_utf8(backup)) {
    describe_content(opt, link->sav, backup, r, e, str);
    e->kept = HTS_TRUE;
    freet(backup);
    return;
  }
  freet(backup);
  describe_file(opt, link->sav, r, e, str);
  if (listed_here(m, link->sav, HTS_TRUE))
    e->partial = HTS_TRUE;
  else
    e->kept = HTS_TRUE;
}

const char *hts_manifest_error_code(int status, const char *msg,
                                    hts_boolean cancelled) {
  const char *const stop = msg != NULL ? back_stop_token(msg) : NULL;

  if (stop != NULL)
    return stop;
  if (cancelled)
    return "cancelled";
  if (statuscode_is_http(status))
    return NULL;
  switch ((BackStatusCode) status) {
  case STATUSCODE_TIMEOUT:
    return "timeout";
  case STATUSCODE_SLOW:
    return "too_slow";
  case STATUSCODE_CONNERROR:
    return "connection";
  case STATUSCODE_SSL_HANDSHAKE:
    return "tls";
  case STATUSCODE_TOO_BIG:
    return "too_big";
  case STATUSCODE_EXCLUDED:
    return "mime";
  case STATUSCODE_IO_FATAL:
  case STATUSCODE_IO_ERROR:
    return "write";
  case STATUSCODE_INVALID:
    return "invalid";
  case STATUSCODE_NON_FATAL:
  case STATUSCODE_TEST_OK:
    break;
  }
  return "error";
}

void hts_manifest_redirected(httrackp *opt, int index) {
  const lien_url *const link = opt->manifest ? link_at(opt, index) : NULL;
  char BIGSTK url[HTS_URLMAXSIZE * 2];

  if (link == NULL || link->precedent == index)
    return;
  hts_link_url_nologin(link->adr, link->fil, HTS_BUF(url));
  coucal_write(manifest_state(opt)->redirects, url, link->precedent);
}

void hts_manifest_record(httrackp *opt, int index, const htsblk *r,
                         hts_boolean cancelled) {
  const lien_url *link;
  const kept_answer *kept;
  int last;
  hts_boolean superseded;
  hts_manifest *m;
  hts_manifest_entry e;
  manifest_strings BIGSTK str;
  String line = STRING_EMPTY;

  if (!opt->manifest || index <= 0 || index >= opt->lien_tot)
    return;
  link = heap_at(opt, index);
  if (link == NULL || link->testmode || link->adr == NULL ||
      link->fil == NULL || link->adr[0] == '\0' || link->fil[0] == '\0' ||
      strcmp(link->fil, "/robots.txt") == 0) /* the engine's, never saved */
    return;
  /* a retry queued the URL again under the same name */
  last = hash_read(opt->hash, link->adr, link->fil, HASH_STRUCT_ADR_PATH);
  superseded = last > index && strcmp(heap_sav(opt, last), link->sav) == 0;
  m = manifest_open(opt);
  if (m == NULL)
    return;

  /* a URL keeps its first written line */
  hts_link_url_nologin(link->adr, link->fil, HTS_BUF(str.url));
  if (coucal_exists(m->written, str.url))
    return;

  memset(&e, 0, sizeof(e));
  e.url = str.url;
  e.status = r->statuscode;
  e.mime = r->contenttype;
  e.time = time(NULL);
  kept = (const kept_answer *) coucal_get_pvoid(m->kept, str.url);
  if (cancelled) {
    e.error = r->msg[0] != '\0' ? r->msg : "cancelled";
    describe_left(opt, m, index, link, r, &e, &str);
  } else if (kept != NULL) {
    /* the update failed, so the copy on disk is the previous run's */
    e.status = kept->status;
    e.error = kept->msg;
    e.kept = HTS_TRUE;
    if (owns_save_name(opt, m, index, link))
      describe_file(opt, link->sav, r, &e, &str);
  } else if (!HTTP_IS_OK(r->statuscode)) {
    e.error = r->msg;
    set_location(&e, r->location, link->adr, link->fil, &str);
    /* an error page or a moved page saved in place of the answer */
    if (!statuscode_is_http(r->statuscode))
      describe_left(opt, m, index, link, r, &e, &str);
    else if (owns_save_name(opt, m, index, link))
      describe_file(opt, link->sav, r, &e, &str);
  } else {
    /* a forced cache reuse asked the server nothing */
    e.unchanged = r->notmodified && !r->warc_forced_notmodified;
    e.cached = r->notmodified && r->warc_forced_notmodified;
    /* a success just saved this link's own answer at its name */
    if (link->sav[0] != '\0' && fexist_utf8(link->sav))
      describe_file(opt, link->sav, r, &e, &str);
  }
  if (e.error != NULL)
    e.error_code = hts_manifest_error_code(e.status, e.error, cancelled);
  /* a sitemap is its own parent */
  if (link->precedent != index)
    set_referrer(opt, m, &e, link->precedent, &str);

  /* a line that a retry or a saving entry may replace waits until close */
  if (superseded || link->sav[0] == '\0') {
    char *held;

    hts_manifest_line(&e, &line);
    held = strdupt(StringBuff(line));
    if (held != NULL)
      coucal_write_pvoid(m->held, str.url, held);
    StringFree(line);
  } else {
    manifest_put(opt, m, &e);
  }
}

void hts_manifest_orphan(httrackp *opt, const char *adr, const char *fil,
                         const char *referer_adr, const char *referer_fil,
                         const htsblk *r, hts_boolean cancelled) {
  hts_manifest *m;
  hts_manifest_entry e;
  manifest_strings BIGSTK str;

  if (!opt->manifest || adr[0] == '\0' || fil[0] == '\0' ||
      strcmp(fil, "/robots.txt") == 0)
    return;
  m = manifest_open(opt);
  if (m == NULL)
    return;
  hts_link_url_nologin(adr, fil, HTS_BUF(str.url));
  if (coucal_exists(m->written, str.url))
    return;
  memset(&e, 0, sizeof(e));
  e.url = str.url;
  e.status = r->statuscode;
  e.mime = r->contenttype;
  e.time = time(NULL);
  if (cancelled || !HTTP_IS_OK(r->statuscode)) {
    e.error = r->msg[0] != '\0' ? r->msg : "cancelled";
    e.error_code = hts_manifest_error_code(e.status, e.error, cancelled);
    set_location(&e, r->location, adr, fil, &str);
  }
  /* the start URLs' pseudo page is no referrer */
  set_referrer(
      opt, m, &e,
      hash_read(opt->hash, referer_adr, referer_fil, HASH_STRUCT_ADR_PATH),
      &str);
  manifest_put(opt, m, &e);
}

hts_boolean hts_manifest_close_opt(httrackp *opt) {
  hts_manifest *m;
  hts_boolean written;

  if (opt == NULL || opt->manifest_state == NULL)
    return HTS_TRUE;
  m = (hts_manifest *) opt->manifest_state;
  {
    struct_coucal_enum it = coucal_enum_new(m->held);
    const coucal_item *item;

    while ((item = coucal_enum_next(&it)) != NULL) {
      const char *const held = (const char *) item->value.ptr;

      manifest_write(opt, m, held, strlen(held));
    }
  }
  written = !m->failed;
  if (m->fp != NULL && fclose(m->fp) != 0) {
    hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "could not write %s",
                  HTS_MANIFEST_FILE);
    written = HTS_FALSE;
  }
  coucal_delete(&m->written);
  coucal_delete(&m->held);
  coucal_delete(&m->kept);
  coucal_delete(&m->redirects);
  hts_mutexlock(&manifest_mutex);
  coucal_delete(&m->listed);
  coucal_delete(&m->backups);
  freet(m);
  opt->manifest_state = NULL;
  hts_mutexrelease(&manifest_mutex);
  return written;
}
