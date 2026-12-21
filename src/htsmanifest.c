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

#include "htsarrays.h"
#include "htscharset.h"
#include "htscore.h"
#include "htsctype.h"
#include "htsencoding.h"
#include "htshash.h"
#include "htsio.h"
#include "htspatterns.h"
#include "htsrun.h"
#include "htslib.h"
#include "htssafe.h"
#include "htsthread.h"
#include "htstools.h"
#include "htswarc.h"
#include "httrack-library.h"
#include "coucal/coucal.h"

#include <stdio.h>
#include <string.h>

/* A table used as a set stores this value, because only its keys count. */
#define MANIFEST_IN_SET 0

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
  coucal listed;      /* save names this run put in the mirror */
  coucal redirects;   /* referrer index by URL, for links that redirected */
  coucal cut;         /* URLs an earlier attempt left cut short on disk */
} hts_manifest;

/* FTP threads write `listed`, so it and the state's lifetime take this lock. */
static htsmutex manifest_mutex = HTSMUTEX_INIT;

/* What the server answered for a copy kept from the previous run. */
typedef struct kept_answer {
  int status;
  int stop_reason;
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
  if (e->payload_sha256 != NULL && e->payload_sha256[0] != '\0') {
    char hash[80];

    snprintf(hash, sizeof(hash), "sha256:%s", e->payload_sha256);
    hts_json_field_string(out, "payload_hash", hash);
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
    m->cut = coucal_new(0);
    coucal_set_name(m->cut, "manifest_cut");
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
  char payload_sha256[65];
  char title[MANIFEST_TITLE_MAX + 1];
} manifest_strings;

/* Fill the path, size, hash and title of `e` from the saved file at `path`. */
static void describe_file(httrackp *opt, const char *path, const htsblk *r,
                          hts_manifest_entry *e, manifest_strings *str) {
  const char *const root = StringBuff(opt->path_html_utf8);
  const size_t root_len = strlen(root);

  e->path = strncmp(path, root, root_len) == 0 ? path + root_len : path;
  e->size = fsize_utf8(path);
  if (hts_sha256_hex_file(path, HTS_BUF(str->sha256)))
    e->sha256 = str->sha256;
  if (is_html_mime(r->contenttype)) {
    read_title(path, r->charset, HTS_BUF(str->title));
    e->title = str->title;
  }
}

/* Hash the body taken before parsing, the body `r` holds, or the saved file
   when the parser never rewrites its type. */
static void describe_payload(httrackp *opt, const lien_url *link,
                             const htsblk *r, const hts_fetch_end *end,
                             hts_manifest_entry *e, manifest_strings *str) {
  const hts_buf out = HTS_BUF(str->payload_sha256);
  hts_boolean ok = HTS_FALSE;

  if (end->payload_sha256[0] != '\0') {
    e->payload_sha256 = end->payload_sha256;
    return;
  }
  if (r->adr != NULL)
    ok = hts_sha256_hex_mem(hts_blk_body(r), out);
  else if (!is_hypertext_mime(opt, r->contenttype, link->fil) &&
           !may_be_hypertext_mime(opt, r->contenttype, link->fil))
    ok = hts_sha256_hex_file(link->sav, out);
  if (ok)
    e->payload_sha256 = str->payload_sha256;
}

/* Set e->location to the absolute form of a Location header. */
static void set_location(hts_manifest_entry *e, const char *location,
                         const char *adr, const char *fil,
                         manifest_strings *str) {
  lien_adrfil BIGSTK af;
  char BIGSTK target[HTS_URLMAXSIZE * 2];

  if (location == NULL)
    return;
  strclipbuff(target, sizeof(target), location);
  url_drop_fragment(target);
  if (ident_url_relatif(target, adr, fil, &af) >= 0)
    hts_link_url_nologin(af.adr, af.fil, HTS_BUF(str->location));
  else
    strcpybuff(str->location, target);
  e->location = str->location;
}

/* Return the link of index `i`, or NULL when it has no URL. */
static const lien_url *link_at(httrackp *opt, int i) {
  const lien_url *const link =
      i > 0 && i < opt->lien_tot ? heap_at(opt, i) : NULL;

  return link != NULL && link->adr != NULL && link->fil != NULL ? link : NULL;
}

/* Point e->referrer at the URL of link `parent`, or, when `parent` is a
   redirect, at the page that linked to the first redirect. */
static void set_referrer(httrackp *opt, hts_manifest *m, hts_manifest_entry *e,
                         int parent, manifest_strings *str) {
  const lien_url *link = link_at(opt, parent);
  int hops;

  /* a link's precedent is older, but a chain may still loop */
  for (hops = 0; link != NULL && hops < opt->lien_tot; hops++) {
    intptr_t from;

    hts_link_url_nologin(link->adr, link->fil, HTS_BUF(str->referrer));
    if (!coucal_read(m->redirects, str->referrer, &from))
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
  coucal_write(m->written, e->url, MANIFEST_IN_SET);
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

/* Remember that the copy at `url` was kept after the failure `status`. */
static void keep_answer(hts_manifest *m, const char *url, int status,
                        int stop_reason, const char *msg) {
  kept_answer *const k = malloct(sizeof(*k));

  if (k == NULL)
    return;
  k->status = status;
  k->stop_reason = stop_reason;
  strclipbuff(k->msg, sizeof(k->msg), msg);
  coucal_write_pvoid(m->kept, url, k);
}

void hts_manifest_kept(httrackp *opt, const char *adr, const char *fil,
                       int status, const char *msg) {
  char BIGSTK url[HTS_URLMAXSIZE * 2];

  if (!opt->manifest)
    return;
  hts_link_url_nologin(adr, fil, HTS_BUF(url));
  keep_answer(manifest_state(opt), url, status, HTS_RUN_REASON_NONE, msg);
}

/* Open the manifest and start `e`, the line of adr/fil, unless that URL has
   one already. */
static hts_boolean line_start(httrackp *opt, const char *adr, const char *fil,
                              hts_manifest **m, hts_manifest_entry *e,
                              manifest_strings *str) {
  if (!opt->manifest || adr[0] == '\0' || fil[0] == '\0' ||
      strcmp(fil, "/robots.txt") == 0) /* the engine's, never saved */
    return HTS_FALSE;
  *m = manifest_open(opt);
  if (*m == NULL)
    return HTS_FALSE;
  hts_link_url_nologin(adr, fil, HTS_BUF(str->url));
  if (coucal_exists((*m)->written, str->url))
    return HTS_FALSE;
  memset(e, 0, sizeof(*e));
  e->url = str->url;
  e->status = STATUSCODE_INVALID;
  e->time = time(NULL);
  return HTS_TRUE;
}

void hts_manifest_listed(httrackp *opt, const char *save) {
  hts_manifest *m;

  if (!opt->manifest || save == NULL || save[0] == '\0')
    return;
  hts_mutexlock(&manifest_mutex);
  m = (hts_manifest *) opt->manifest_state;
  if (m != NULL)
    coucal_write(m->listed, save, MANIFEST_IN_SET);
  hts_mutexrelease(&manifest_mutex);
}

void hts_manifest_hop(httrackp *opt, int parent, const char *adr,
                      const char *fil, const htsblk *r, const char *moved_adr,
                      const char *moved_fil) {
  hts_manifest *m;
  hts_manifest_entry e;
  manifest_strings BIGSTK str;

  hts_patterns_url_done(opt, adr, fil, r->statuscode, HTS_FALSE);
  if (!line_start(opt, adr, fil, &m, &e, &str))
    return;
  e.status = r->statuscode;
  e.error = r->msg;
  hts_link_url_nologin(moved_adr, moved_fil, HTS_BUF(str.location));
  e.location = str.location;
  set_referrer(opt, m, &e, parent, &str);
  manifest_put(opt, m, &e);
}

/* Is the file at the name of `link` owned by link `index`? A redirect hands
   the name on, and a retry takes it. */
static hts_boolean names_own_file(httrackp *opt, int index,
                                  const lien_url *link) {
  return link->sav[0] != '\0' &&
         hash_read(opt->hash, link->sav, NULL, HASH_STRUCT_FILENAME) == index &&
         fexist_utf8(link->sav);
}

/* Did this run save the file of link `index`? */
static hts_boolean owns_save_name(httrackp *opt, hts_manifest *m, int index,
                                  const lien_url *link) {
  hts_boolean listed;

  if (!names_own_file(opt, index, link))
    return HTS_FALSE;
  hts_mutexlock(&manifest_mutex);
  listed = coucal_exists(m->listed, link->sav) ? HTS_TRUE : HTS_FALSE;
  hts_mutexrelease(&manifest_mutex);
  return listed;
}

/* Describe the file that the failed transfer `r` of link `index` left at its
   name. */
static void describe_left(httrackp *opt, hts_manifest *m, int index,
                          const lien_url *link, const htsblk *r,
                          const hts_fetch_end *end, hts_manifest_entry *e,
                          manifest_strings *str) {
  if (!names_own_file(opt, index, link))
    return;
  describe_file(opt, link->sav, r, e, str);
  /* an earlier attempt may have left the cut copy that stands */
  e->partial = end->wrote || coucal_exists(m->cut, e->url);
  e->kept = !e->partial;
}

const char *hts_manifest_error_code(int status, int stop_reason,
                                    hts_boolean cancelled) {
  if (stop_reason != HTS_RUN_REASON_NONE)
    return hts_run_reason_name((hts_run_reason) stop_reason);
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
  case STATUSCODE_CHALLENGE:
    return "challenge";
  case STATUSCODE_ADDR_REFUSED:
    return "private_address";
  case STATUSCODE_TEST_OK: /* a live link, not a failure */
    return NULL;
  case STATUSCODE_NON_FATAL:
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

/* The error_code of the fetch `r` that ended as `end`. */
static const char *fetch_error_code(const htsblk *r, const hts_fetch_end *end,
                                    hts_boolean cancelled) {
  /* A cut FTP body is invalid so that no retry follows, but report the
     connection. */
  const int status = end->cut_short ? STATUSCODE_CONNERROR : r->statuscode;

  return hts_manifest_error_code(status, end->stop_reason, cancelled);
}

/* Did the user or a stop cut the transfer short? */
static hts_boolean fetch_was_cut(const hts_fetch_end *end,
                                 hts_boolean cancelled) {
  return cancelled || end->stop_reason != HTS_RUN_REASON_NONE;
}

void hts_manifest_record(httrackp *opt, int index, const htsblk *r,
                         const hts_fetch_end *end, hts_boolean cancelled) {
  const lien_url *link;
  const kept_answer *kept;
  int last, own;
  hts_boolean superseded;
  hts_manifest *m;
  hts_manifest_entry e;
  manifest_strings BIGSTK str;
  String line = STRING_EMPTY;

  hts_patterns_link_done(opt, index, r->statuscode,
                         fetch_was_cut(end, cancelled));
  if (!opt->manifest || index <= 0 || index >= opt->lien_tot)
    return;
  link = heap_at(opt, index);
  if (link == NULL || link->testmode || link->adr == NULL || link->fil == NULL)
    return;
  /* a URL keeps its first written line */
  if (!line_start(opt, link->adr, link->fil, &m, &e, &str))
    return;
  /* a retry queued the URL again under the same name, which it now owns */
  last = hash_read(opt->hash, link->adr, link->fil, HASH_STRUCT_ADR_PATH);
  superseded = last > index && strcmp(heap_sav(opt, last), link->sav) == 0;
  own = superseded ? last : index;

  e.status = r->statuscode;
  e.mime = r->contenttype;
  kept = (const kept_answer *) coucal_get_pvoid(m->kept, str.url);
  if (cancelled) {
    e.error = r->msg[0] != '\0' ? r->msg : "cancelled";
    describe_left(opt, m, own, link, r, end, &e, &str);
    e.error_code = fetch_error_code(r, end, HTS_TRUE);
  } else if (kept != NULL && r->notmodified) {
    /* the update failed, so the copy on disk is the previous run's */
    e.status = kept->status;
    e.error = kept->msg;
    e.error_code =
        hts_manifest_error_code(kept->status, kept->stop_reason, HTS_FALSE);
    e.kept = HTS_TRUE;
    if (owns_save_name(opt, m, own, link))
      describe_file(opt, link->sav, r, &e, &str);
  } else if (!HTTP_IS_OK(r->statuscode)) {
    e.error = r->msg;
    e.error_code = fetch_error_code(r, end, HTS_FALSE);
    set_location(&e, r->location, link->adr, link->fil, &str);
    /* an error page or a moved page saved in place of the answer */
    if (!statuscode_is_http(r->statuscode))
      describe_left(opt, m, own, link, r, end, &e, &str);
    else if (owns_save_name(opt, m, own, link))
      describe_file(opt, link->sav, r, &e, &str);
  } else {
    /* a forced cache reuse asked the server nothing */
    e.unchanged = r->notmodified && !r->warc_forced_notmodified;
    e.cached = r->notmodified && r->warc_forced_notmodified;
    /* a success just saved this link's own answer at its name */
    if (link->sav[0] != '\0' && fexist_utf8(link->sav)) {
      describe_file(opt, link->sav, r, &e, &str);
      describe_payload(opt, link, r, end, &e, &str);
    }
  }
  if (e.partial)
    coucal_write(m->cut, str.url, MANIFEST_IN_SET);
  /* a retry that only reuses the copy reports this failure */
  if (superseded && e.kept && e.error != NULL && kept == NULL)
    keep_answer(m, str.url, e.status, end->stop_reason, e.error);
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
                         const htsblk *r, const hts_fetch_end *end,
                         hts_boolean cancelled) {
  hts_manifest *m;
  hts_manifest_entry e;
  manifest_strings BIGSTK str;

  hts_patterns_url_done(opt, adr, fil, r->statuscode,
                        fetch_was_cut(end, cancelled));
  if (!line_start(opt, adr, fil, &m, &e, &str))
    return;
  e.status = r->statuscode;
  e.mime = r->contenttype;
  if (cancelled || !HTTP_IS_OK(r->statuscode)) {
    e.error = r->msg[0] != '\0' ? r->msg : "cancelled";
    e.error_code = fetch_error_code(r, end, cancelled);
    set_location(&e, r->location, adr, fil, &str);
  }
  /* the start URLs' pseudo page is no referrer */
  set_referrer(
      opt, m, &e,
      hash_read(opt->hash, referer_adr, referer_fil, HASH_STRUCT_ADR_PATH),
      &str);
  manifest_put(opt, m, &e);
}

/* Order held lines by URL. */
static int held_cmp(const void *a, const void *b) {
  const coucal_item *const *const ia = (const coucal_item *const *) a;
  const coucal_item *const *const ib = (const coucal_item *const *) b;

  return strcmp((const char *) (*ia)->name, (const char *) (*ib)->name);
}

hts_boolean hts_manifest_close_opt(httrackp *opt) {
  hts_manifest *m;
  hts_boolean written;

  if (opt == NULL || opt->manifest_state == NULL)
    return HTS_TRUE;
  m = (hts_manifest *) opt->manifest_state;
  {
    /* coucal's order changes with its random key: sort for a stable file */
    TypedArray(const coucal_item *) held = EMPTY_TYPED_ARRAY;
    struct_coucal_enum it = coucal_enum_new(m->held);
    const coucal_item *item;
    size_t i;

    /* out of memory, a line goes out unsorted rather than not at all */
    while ((item = coucal_enum_next(&it)) != NULL) {
      if (!TypedArrayPush(held, item)) {
        const char *const line = (const char *) item->value.ptr;

        manifest_write(opt, m, line, strlen(line));
      }
    }
    qsort(TypedArrayElts(held), TypedArraySize(held),
          sizeof(const coucal_item *), held_cmp);
    for (i = 0; i < TypedArraySize(held); i++) {
      const char *const line = (const char *) TypedArrayNth(held, i)->value.ptr;

      manifest_write(opt, m, line, strlen(line));
    }
    TypedArrayFree(held);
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
  coucal_delete(&m->cut);
  hts_mutexlock(&manifest_mutex);
  coucal_delete(&m->listed);
  freet(m);
  opt->manifest_state = NULL;
  hts_mutexrelease(&manifest_mutex);
  return written;
}
