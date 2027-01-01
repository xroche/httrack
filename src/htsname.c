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
/*       savename routine (compute output filename)             */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htscore.h"
#include "htsname.h"
#include "md5.h"
#include "htsmd5.h"
#include "htsshared.h"
#include "htstools.h"
#include "htscharset.h"
#include "htsencoding.h"
#include "htsescape.h"
#include "htssniff.h"
#include "htscodec.h"
#include "htszlib.h"
#include "htsmirror.h"
#include "htsmanifest.h"
#include "htscontrol.h"
#include "htsevents.h"
#include <limits.h>
#include <stdint.h>

#define MAX_EXT_LEN 12 /* longest tail kept across a cut, sans the dot */
#define DELAYED_ID_MAX_DIGITS 8 /* a delayedId in hex */

/* Clipped to the whole buffer: the length shortener downstream still has to
   see this name's extension to reserve it (#852). */
#define ADD_STANDARD_PATH                                                      \
  { /* add path */                                                             \
    char BIGSTK buff[HTS_URLMAXSIZE * 4];                                      \
    size_t len;                                                                \
    strcpybuff(buff, afs->save);                                               \
    strncatbuff(buff, start_pos, nom_pos - start_pos);                         \
    len = strlen(buff);                                                        \
    /* too long: shorten the longest directories, never drop one */            \
    if (len >= sizeof(afs->save))                                              \
      save_trim_dirs(buff, len, len - (sizeof(afs->save) - 1));                \
    afs->save[0] = '\0';                                                       \
    url_savename_addstr(HTS_BUF(afs->save), buff);                             \
  }

/* Avoid stupid DOS system folders/file such as 'nul' */
/* Based on linux/fs/umsdos/mangle.c */
/* Hand-grouped rows; clang-format reflows the table into a blob. */
/* clang-format off */
static const char *const hts_tbdev[] = {
  "prn", "con", "aux", "nul",
  "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9",
  "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
  "com0", "lpt0",
  /* superscript 1, 2 and 3 */
  "com\xc2\xb9", "com\xc2\xb2", "com\xc2\xb3",
  "lpt\xc2\xb9", "lpt\xc2\xb2", "lpt\xc2\xb3",
  "conin$", "conout$", "clock$",
  "emmxxxx0", "xmsxxxx0", "setverxx",
  ""
};
/* clang-format on */

/* A URL naming an engine directory would destroy the cache (#774). */
static const char *const hts_tbreserved[] = {"hts-cache", "hts-tmp",
                                             "hts-bundles", ""};

/* True when spaces then an extension, or the component's end, follow: Windows
   drops those spaces, so "nul .txt" is NUL. */
static hts_boolean spacesToExtension(const char *s) {
  if (*s != ' ')
    return HTS_FALSE;
  while (*s == ' ')
    s++;
  return *s == '\0' || *s == '/' || *s == '.' ? HTS_TRUE : HTS_FALSE;
}

/* True once the component holds only what cleanEndingSpaceOrDot() strips. */
static hts_boolean strippedToComponentEnd(const char *s) {
  while (*s == ' ' || *s == '.')
    s++;
  return *s == '\0' || *s == '/' ? HTS_TRUE : HTS_FALSE;
}

/* Step over the code points a case-folding file system drops. */
static const char *skipDropped(const char *s) {
  hts_span rest = hts_span_of(s);

  while (!hts_span_empty(rest)) {
    hts_span next = rest;

    if (hts_fsfold_next(&next).len != 0)
      break;
    rest = next;
  }
  return rest.p;
}

/* Return hts_fsfold_prefix() of name in the component at c, up to '/'. */
static size_t foldedNameAt(const char *c, const char *name) {
  return hts_fsfold_prefix(hts_span_at(c, strcspn(c, "/")), hts_span_of(name));
}

/* Return the byte length of the names entry at c, or 0. */
static size_t reservedNameAt(const char *c, const char *const *names,
                             hts_boolean host) {
  int i;

  for (i = 0; names[i][0] != '\0'; i++) {
    const size_t len = foldedNameAt(c, names[i]);
    const char *end;

    if (len == 0)
      continue;
    end = skipDropped(c + len);
    if (host) {
      /* Only a trailing run ends a host directory (#842), or aux.example.com
         would be renamed. A hostname holds no space. */
      if (strippedToComponentEnd(end) || spacesToExtension(end))
        return len;
    } else {
      switch ((int) *end) {
      case '\0':
      case '/':
      case '.':
        return len;
      case ' ':
        if (spacesToExtension(end))
          return len;
        break;
      }
    }
  }
  return 0;
}

/* Append '_' to the LEN-byte name at C. */
static void escapeNameAt(hts_buf save, char *c, size_t len) {
  const size_t total = strlen(save.p);

  /* a full buffer loses the name's last character, never the path's tail */
  if (total < save.size - 1) {
    memmove(c + len + 1, c + len, total - (size_t) (c - save.p) - len + 1);
    c[len] = '_';
  } else {
    size_t last = len - 1;

    while (last > 0 && ((unsigned char) c[last] & 0xC0) == 0x80)
      last--;
    c[last] = '_';
    memmove(c + last + 1, c + len, total - (size_t) (c - save.p) - len + 1);
  }
}

/* Replace foo/<reserved>/bar by foo/<reserved>_/bar, matching a whole path
   component only (as a case-folding file system reads it). */
static void escapeReservedNames(hts_buf save, const char *const *names,
                                hts_boolean host_first) {
  char *c = save.p;
  hts_boolean host;

  if (save.size == 0)
    return;
  /* a host with no '/' after it opens a file name, as with "%h.%t" */
  host = host_first && strchr(c + strspn(c, "/"), '/') != NULL;
  for (;;) {
    const size_t len = reservedNameAt(c, names, host);

    if (len != 0)
      escapeNameAt(save, c, len);
    if (*c != '/' && *c != '\0')
      host = HTS_FALSE;
    c = strchr(c, '/');
    if (c == NULL)
      break;
    c++;
  }
}

size_t hts_engine_name_len(const char *c) {
  static const char *const names[] = {".httrackrc",
                                      "httrackrc",
                                      "cookies.txt",
                                      "httrack-plugin",
                                      "httrack-plugin.dll",
                                      "libhttrack-plugin.so",
                                      ""};
  int i;

  if (strchr(c, '/') == NULL) {
    const hts_span name = hts_span_trim(hts_span_of(c), "", " .");
    const size_t prefix = foldedNameAt(c, "hts-");
    size_t k = name.len;

    if (prefix != 0)
      return prefix - 1; /* hts_-, so a second pass leaves it alone */
    /* a login bundle: folding neither makes nor drops a '.' */
    while (k > 0 && name.p[k - 1] != '.')
      k--;
    if (k > 0) {
      const hts_span ext = hts_span_skip(name, k - 1);
      const size_t len = hts_fsfold_prefix(ext, hts_span_of(".hts"));

      if (len != 0 && skipDropped(ext.p + len) >= hts_span_end(name))
        return k - 1 + len;
    }
  }
  for (i = 0; names[i][0] != '\0'; i++) {
    const size_t len = foldedNameAt(c, names[i]);

    if (len != 0 && strippedToComponentEnd(skipDropped(c + len)))
      return len;
  }
  return 0;
}

/* Does opt's naming put the host directory first in every save name? */
static hts_boolean url_savename_host_first(const httrackp *opt) {
  if (opt->savename_type == -1) {
    const char *a = StringBuff(opt->savename_userdef);

    while (*a == '/') /* stripped from the name later */
      a++;
    if (*a++ != '%')
      return HTS_FALSE;
    if (*a == 's')
      a++;
    return *a == 'h' || *a == 'H';
  }
  /* an odd thousands digit drops the top directory */
  if ((opt->savename_type / 1000) % 2 != 0)
    return HTS_FALSE;
  if (opt->savename_type % 100 == 0)
    return opt->savename_type != 100;
  /* an even hundreds digit writes "web" there */
  return (opt->savename_type / 100) % 2 != 0;
}

static void escapeEngineNames(hts_buf save, hts_boolean host_first) {
  if (save.size != 0) {
    const size_t len = hts_engine_name_len(save.p);

    if (len != 0)
      escapeNameAt(save, save.p, len);
  }
  escapeReservedNames(save, hts_tbreserved, host_first);
}

void url_savename_escape_engine(hts_buf save) {
  escapeEngineNames(save, HTS_TRUE);
}

void url_savename_escape_reserved(hts_buf save, hts_boolean host_first) {
  escapeEngineNames(save, host_first);
  escapeReservedNames(save, hts_tbdev, host_first);
}

/* Strip all // */
static void cleanDoubleSlash(char *s) {
  int i, j;

  for(i = 0, j = 0; s[i] != '\0'; i++) {
    if (s[i] == '/' && i != 0 && s[i - 1] == '/') {
      continue;
    }
    if (i != j) {
      s[j] = s[i];
    }
    j++;
  }
  // terminating \0
  if (i != j) {
    s[j] = s[i];
  }
}

/* Drop every leading '/': the name is joined to the output directory, so one
   left behind makes it absolute. */
static void stripLeadingSlashes(char *s) {
  const char *start = s;

  while (*start == '/')
    start++;
  if (start != s)
    memmove(s, start, strlen(start) + 1);
}

/* Strip all ending . or ' ' (windows-forbidden) */
static void cleanEndingSpaceOrDot(char *s) {
  int i, j, lastWriteEnd;

  for(i = 0, j = 0, lastWriteEnd = 0; i == 0 || s[i - 1] != '\0'; i++) {
    if (s[i] == '/' || s[i] == '\0') {
      // Last write was not good, revert
      if (j != lastWriteEnd) {
        j = lastWriteEnd;
      }
    }
     
    if (i != j) {
      s[j] = s[i];
    }
    j++;

    // Commit good candidate for terminating character
    if (s[i] != ' ' && s[i] != '.') {
      lastWriteEnd = j;
    }
  }
}

/* Does --clean-urls keep ':', '~' and a final '.' in names? Not on Windows,
   which forbids them. */
static hts_boolean clean_urls_keeps_chars(const httrackp *opt) {
#ifdef _WIN32
  (void) opt;
  return HTS_FALSE;
#else
  return opt->clean_urls;
#endif
}

/* Strip each component's ending spaces, and its ending dots only when it
   holds nothing else, so "D.C." keeps its name and ".." still goes. */
static void cleanEndingSpace(char *s) {
  char *const end = s + strlen(s);
  char *seg = s, *out = s;

  while (seg <= end) {
    char *const stop = seg + strcspn(seg, "/");
    char *last = stop;

    while (last > seg && last[-1] == ' ')
      last--;
    if (strippedToComponentEnd(seg))
      last = seg;
    memmove(out, seg, (size_t) (last - seg));
    out += last - seg;
    if (*stop == '\0')
      break;
    *out++ = '/';
    seg = stop + 1;
  }
  *out = '\0';
}

/* Strip the ending dots or spaces of each component that Windows forbids. */
static void clean_ending(const httrackp *opt, char *s) {
  if (clean_urls_keeps_chars(opt))
    cleanEndingSpace(s);
  else
    cleanEndingSpaceOrDot(s);
}

/* Does the last component of save end in a page extension? */
static hts_boolean save_is_page(const char *save) {
  const char *const dot = hts_path_ext_dot(save, "/");

  return dot != NULL && ishtml_ext(hts_span_of(dot + 1)) == 1;
}

/* Break a page extension that a cleanup or cut created: append '_', or
   overwrite the last byte in 8.3 mode or when save is full (NOTES.HT_). */
static void save_unmake_page(hts_buf save, hts_boolean was_page,
                             hts_boolean in_place) {
  const size_t len = strlen(save.p);

  if (was_page || len == 0 || !save_is_page(save.p))
    return;
  if (in_place || !hts_buf_try_cat(save, "_"))
    save.p[len - 1] = '_';
}

/* Rename a component named like httrack's temporary folder, whose '~' the
   --clean-urls cleanup kept. */
static void escapeTmpDir(char *s) {
  char *c = s;

  for (;;) {
    const size_t len = foldedNameAt(c, HTS_TMPDIR);
    const char *const end = len != 0 ? skipDropped(c + len) : c;

    if (len != 0 && (*end == '/' || *end == '\0'))
      c[skipDropped(c) - c] = '_'; /* on the '~', keeping UTF-8 whole */
    c = strchr(c, '/');
    if (c == NULL)
      break;
    c++;
  }
}

/* Rename a component named like structcheck()'s "<file>~N.txt", whose '~' the
   --clean-urls cleanup kept, so no link resumes a file moved aside. */
static void escapeAsideName(char *s) {
  char *seg = s;

  for (;;) {
    const hts_span name = hts_span_at(seg, strcspn(seg, "/"));
    const hts_span ext = hts_span_of(".txt");

    if (hts_span_ends_with_ci(name, ext)) {
      const hts_span stem = hts_span_trim(
          hts_span_at(name.p, name.len - ext.len), "", "0123456789");

      if (hts_span_ends_with(stem, hts_span_of("~")))
        seg[stem.len - 1] = '_';
    }
    if (seg[name.len] == '\0')
      break;
    seg += name.len + 1;
  }
}

/* Escape the engine names that only --clean-urls lets through. */
static void escape_kept_chars(const httrackp *opt, char *s) {
  if (clean_urls_keeps_chars(opt)) {
    escapeTmpDir(s);
    escapeAsideName(s);
  }
}

/* Returns the host folder name under --clean-urls. It keeps today's name,
   because it is the folder people deploy rather than a part of the URL path. */
static const char *clean_urls_host(const httrackp *opt, hts_buf buf,
                                   const char *host) {
  char *c;

  if (!clean_urls_keeps_chars(opt))
    return host;
  hts_buf_cpy(buf, host);
  for (c = buf.p; *c != '\0'; c++) {
    if (*c == ':' || *c == '~')
      *c = '_';
  }
  cleanEndingSpaceOrDot(buf.p);
  return buf.p;
}

/* Does name end with the component path, on a component boundary? */
static hts_boolean ends_with_path(const char *name, const char *path) {
  const hts_span n = hts_span_of(name), p = hts_span_of(path);

  return hts_span_ends_with(n, p) &&
         (n.len == p.len || name[n.len - p.len - 1] == '/');
}

/* Under --clean-urls, warn about an HTML page a web server cannot answer at
   its URL path url_path, and once about a name holding ':'. */
static void clean_urls_check_page(httrackp *opt, const char *adr,
                                  const char *fil_complete,
                                  const char *url_path, const char *save) {
  const char *rel = save;
  const char *path = url_path;
  const char *const dot = hts_path_ext_dot(save, "/");
  char BIGSTK folder[HTS_URLMAXSIZE * 2];

  if (dot == NULL || ishtml_ext(hts_span_of(dot + 1)) != 1)
    return;
  if (strncmp(rel, StringBuff(opt->path_html_utf8),
              StringLength(opt->path_html_utf8)) == 0)
    rel += StringLength(opt->path_html_utf8);
  while (*path == '/')
    path++;
  /* the saved path ends with the page, or with the folder index a server
     answers it with, and whatever folder precedes it is the one to deploy */
  strcpybuff(folder, path);
  if (folder[0] != '\0' && hts_lastchar(folder) != '/')
    (void) !hts_buf_try_cat(HTS_BUF(folder), "/");
  (void) !hts_buf_try_cat(HTS_BUF(folder), DEFAULT_HTML);
  if (!ends_with_path(rel, folder) && !ends_with_path(rel, path))
    hts_log_print(opt, LOG_WARNING,
                  "%s%s saved as %s, which does not answer at its URL",
                  adr_nologin(opt, adr), fil_complete, save);
  if (strchr(rel, ':') != NULL && hts_log_once(opt, HTS_LOGGED_COLON_NAME))
    hts_log_print(opt, LOG_WARNING,
                  "%s holds a ':', so this mirror cannot be copied to Windows",
                  save);
}

/* Wire Content-Type vs URL extension. A patchable wire type beats a generic
   ext, HTS_UNKNOWN_MIME keeps a specific non-HTML ext (#267), and a declared
   disagreement is CONTESTED and sniffed below. */
typedef enum wire_verdict {
  WIRE_KEEPS_EXT,
  WIRE_WINS,
  WIRE_CONTESTED
} wire_verdict;

/* Does the path, query aside, end with a slash? */
static hts_boolean url_path_is_dir(const char *file) {
  const size_t len = strcspn(file, "?");

  return len != 0 && file[len - 1] == '/';
}

/* Is this XML or a playlist at a page name? A browser opens it as a page only
   when its body starts like HTML. */
static hts_boolean xml_at_page_name(const char *mime, const char *file) {
  return ishtml_ext(hts_fil_ext(file)) == 1 &&
         (hts_streq_ci(mime, "text/xml") ||
          hts_streq_ci(mime, "application/xml") ||
          hts_streq_ci(mime, "application/xhtml+xml") ||
          may_be_hypertext_mime__(mime));
}

/* Does a type servers send when unsure (may_unknown2) keep the URL's
   extension? Not at a slash URL, nor XML or a playlist at a page name. */
static hts_boolean kept_type_keeps_ext(httrackp *opt, const char *mime,
                                       const char *file) {
  return may_unknown2(opt, mime, file) && !url_path_is_dir(file) &&
         !xml_at_page_name(mime, file);
}

/* Write to ext the extension a browser gives this type. Does it replace the
   URL's? The type's own does. A subtype replaces only none or a page's, and
   a generic one (bin, or a +xml/+json syntax) only a name that opens as a
   page, and xml not an XML one. A slash URL's index.html takes any type's
   extension. */
static hts_boolean browser_ext_replaces(hts_buf ext, const char *mime,
                                        hts_span body, const char *file) {
  const hts_span old = hts_fil_ext(file);
  const hts_ext_kind kind = hts_mime_browser_ext(ext, mime, body);

  if (url_path_is_dir(file))
    return HTS_TRUE;
  switch (kind) {
  case HTS_EXT_TYPE:
    return HTS_TRUE;
  case HTS_EXT_SUBTYPE:
    return old.len == 0 || ishtml_ext(old) == 1;
  case HTS_EXT_GENERIC:
    return hts_ext_opens_as_page(old) &&
           (ishtml_ext(old) == 1 || strcmp(ext.p, "xml") != 0);
  }
  return HTS_FALSE;
}

static wire_verdict wire_ext_verdict(httrackp *opt, const char *wiremime,
                                     const char *file, hts_buf urlmime) {
  if (kept_type_keeps_ext(opt, wiremime, file))
    return WIRE_KEEPS_EXT; /* type kept verbatim (keep-list / bogus-multiple) */
  urlmime.p[0] = '\0';
  /* type implied by the URL extension, only when confidently known (flag 0) */
  if (!get_httptype_sized(opt, urlmime.p, urlmime.size, file, 0))
    return WIRE_WINS; /* URL ext implies no known type */
  if (hts_streq_ci(wiremime, urlmime.p))
    return WIRE_KEEPS_EXT; /* agreement (no .htm->.html churn) */
  if (!is_hypertext_mime(opt, urlmime.p, file) &&
      hts_streq_ci(wiremime, HTS_UNKNOWN_MIME))
    return WIRE_KEEPS_EXT; /* no declared type */
  return WIRE_CONTESTED;
}

/* Optional evidence for a contested wire-vs-ext verdict. */
typedef struct sniff_src {
  struct_back *sback;       /* live backing (looked up by adr/fil) */
  const lien_back *headers; /* snapshot: r.adr, else the url_sav file */
  const char *adr, *fil;
  const char *prev_save; /* previous run's save name (cache X-Save) */
} sniff_src;

size_t hts_read_file_head(const char *path, void *buf, size_t len) {
  char catbuff[CATBUFF_SIZE];
  FILE *const fp = FOPEN(fconv(catbuff, sizeof(catbuff), path), "rb");
  size_t n = 0;

  if (fp != NULL) {
    n = fread(buf, 1, len, fp);
    fclose(fp);
  }
  return n;
}

/* Body head of one slot: memory, else the file it writes (url_sav, or tmpfile
   for a compressed stream); inflated so the sniff sees the final body.
 */
static size_t sniff_slot_head(const lien_back *slot, void *buf, size_t len) {
  const htsblk *const r = &slot->r;
  size_t n = 0;

  if (statuscode_is_internal(r->statuscode)) /* a failed fetch has no body */
    return 0;
  if (r->adr != NULL && r->size > 0) {
    n = (size_t) r->size < len ? (size_t) r->size : len;
    memcpy(buf, r->adr, n);
  } else if (r->is_write) {
    /* tmpfile of an uncompressed slot is a backup of an earlier copy */
    const char *const path =
        r->compressed && slot->tmpfile != NULL ? slot->tmpfile : slot->url_sav;

    if (r->out != NULL)
      fflush(r->out);
    if (path[0] != '\0')
      n = hts_read_file_head(path, buf, len);
  }
  if (n > 0 && r->compressed) {
    char raw[HTS_SNIFF_LEN];
    const hts_codec codec = hts_codec_parse(r->contentencoding);

    if (n > sizeof(raw))
      n = sizeof(raw);
    memcpy(raw, buf, n);
    /* the transfer coding was applied last, so it comes off first */
    if (r->transfer_coding != HTS_TE_NONE) {
      n = hts_codec_head(HTS_CODEC_DEFLATE, hts_span_at(raw, n),
                         hts_buf_at(buf, len));
      if (n > sizeof(raw))
        n = sizeof(raw);
      memcpy(raw, buf, n);
    }
    if (codec != HTS_CODEC_IDENTITY)
      n = hts_codec_head(codec, hts_span_at(raw, n), hts_buf_at(buf, len));
  }
  return n;
}

/* Up to len leading body bytes; 0 when unavailable, and always in
   non-delayed mode (its HEAD-probe first run couldn't sniff either). */
static size_t sniff_body_head(httrackp *opt, const sniff_src *src, void *buf,
                              size_t len) {
  size_t n = 0;

  if (src == NULL || opt->savename_delayed == HTS_SAVENAME_DELAYED_NONE)
    return 0;
  /* live backing slot: a snapshot (back_copy_static) loses r.adr/r.out */
  if (src->sback != NULL && src->adr != NULL && src->fil != NULL) {
    const int b = back_index(opt, src->sback, src->adr, src->fil, NULL);

    if (b >= 0)
      n = sniff_slot_head(&src->sback->lnk[b], buf, len);
  }
  if (n == 0 && src->headers != NULL)
    n = sniff_slot_head(src->headers, buf, len);
  return n;
}

/* Contested verdicts: magic proving the URL ext keeps it, else wire wins. */
static int wire_patches_ext(httrackp *opt, const sniff_src *src,
                            const char *wiremime, const char *file) {
  char urlmime[256];

  switch (wire_ext_verdict(opt, wiremime, file, HTS_BUF(urlmime))) {
  case WIRE_KEEPS_EXT:
    return 0;
  case WIRE_WINS:
    return 1;
  case WIRE_CONTESTED:
    break;
  }
  /* contested only for its page name: the body decides */
  const hts_boolean kept = xml_at_page_name(wiremime, file);

  if (src != NULL) {
    if (hts_sniff_mime_known(urlmime)) {
      unsigned char head[HTS_SNIFF_LEN];
      const size_t n = sniff_body_head(opt, src, head, sizeof(head));
      const hts_span body = hts_span_at((const char *) head, n);

      if (n > 0 && kept) /* does a browser open it as a page? */
        return strcmp(hts_sniff_unknown_mime(body), "text/html") == 0 ? 0 : 1;
      if (n > 0)
        return hts_sniff_mime_consistent(body, urlmime) ? 0 : 1;
    }
    /* no bytes: reproduce the previous run's verdict (cached X-Save name) */
    if (src->prev_save != NULL && src->prev_save[0] != '\0') {
      char prevmime[256];

      prevmime[0] = '\0';
      return get_httptype_sized(opt, prevmime, sizeof(prevmime), src->prev_save,
                                0) &&
                     hts_streq_ci(prevmime, urlmime)
                 ? 0
                 : 1;
    }
  }
  return kept ? 0 : 1; /* no body: keep the page name, as before */
}

/* Has the server declared no type? */
static hts_boolean mime_untyped(const char *mime) {
  return !strnotempty(mime) || hts_streq_ci(mime, HTS_UNKNOWN_MIME);
}

hts_boolean hts_ext_sniff_wanted(httrackp *opt, const char *wiremime,
                                 const char *file) {
  char urlmime[256];
  wire_verdict verdict;

  if (wiremime == NULL)
    return HTS_FALSE;
  if (mime_untyped(wiremime)) /* named as its body sniffs */
    return wire_ext_verdict(opt, HTS_UNKNOWN_MIME, file, HTS_BUF(urlmime)) !=
                   WIRE_KEEPS_EXT
               ? HTS_TRUE
               : HTS_FALSE;
  verdict = wire_ext_verdict(opt, wiremime, file, HTS_BUF(urlmime));
  return verdict == WIRE_CONTESTED && hts_sniff_mime_known(urlmime) ? HTS_TRUE
                                                                    : HTS_FALSE;
}

/* Wire-metadata name change: a Content-Disposition filename wins (returns 2),
   else the declared type's ext when wire_patches_ext() allows (returns 1),
   else 0. ext receives the new extension or replacement filename. */
static int resolve_extension(httrackp *opt, const sniff_src *src,
                             const char *cdispo, const char *contenttype,
                             const char *fil, hts_buf ext) {
  if (strnotempty(cdispo)) {
    hts_buf_cpy(ext, cdispo);
    return 2;
  }
  if (wire_patches_ext(opt, src, contenttype, fil)) {
    unsigned char head[HTS_SNIFF_LEN];
    char prevmime[256];
    /* an untyped reply is named as a browser sniffs it */
    const size_t n = mime_untyped(contenttype)
                         ? sniff_body_head(opt, src, head, sizeof(head))
                         : 0;

    /* no bytes: the previous run's name keeps the sniffed type */
    if (n == 0 && mime_untyped(contenttype) && src != NULL &&
        src->prev_save != NULL && src->prev_save[0] != '\0') {
      prevmime[0] = '\0';
      contenttype =
          get_httptype_sized(opt, prevmime, sizeof(prevmime), src->prev_save, 0)
              ? prevmime
              : "application/octet-stream";
    }
    if (browser_ext_replaces(ext, contenttype,
                             hts_span_at((const char *) head, n), fil))
      return 1;
  }
  ext.p[0] = '\0';
  return 0;
}

/* Largest cut of s at or below len that does not split a UTF-8 character. */
static size_t utf8_cut(const char *s, size_t len) {
  while (len > 0 && ((unsigned char) s[len] & 0xC0) == 0x80)
    len--;
  return len;
}

void url_savename_addtail(hts_buf d, const char *sep, const char *s) {
  const size_t slen = strlen(sep) + strlen(s);

  if (slen + 1 > d.size) /* the tail alone does not fit: leave d alone */
    return;
  if (strlen(d.p) + slen + 1 > d.size)
    d.p[utf8_cut(d.p, d.size - slen - 1)] = '\0';
  hts_buf_cat(d, sep);
  hts_buf_cat(d, s);
}

/* Append at most n characters of s, clipped to d. HTS_FALSE if clipped. */
static hts_boolean tmpl_catn(hts_buf d, const char *s, size_t n) {
  size_t i = strlen(d.p);

  for (; *s != '\0' && n != 0 && i + 1 < d.size; n--)
    d.p[i++] = *s++;
  d.p[i] = '\0';
  return *s == '\0' || n == 0 ? HTS_TRUE : HTS_FALSE;
}

static void tmpl_cat(hts_buf d, const char *s) { tmpl_catn(d, s, SIZE_MAX); }

hts_boolean url_query_value(const char *url, const char *name, hts_buf dst) {
  const char *const query = strchr(url, '?');
  hts_query_field f;

  dst.p[0] = '\0';
  if (query == NULL || !hts_query_find(query + 1, name, &f)) {
    return HTS_FALSE;
  }
  /* crawled query text: clip it */
  (void) !hts_buf_put_span_clip(dst, f.val);
  return HTS_TRUE;
}

/* Drop excess bytes off the longest directory segments of save[0..dir_len). */
static void save_trim_dirs(char *save, size_t dir_len, size_t excess) {
  while (excess > 0) {
    size_t i, start = 0, best = 0, best_len = 0, cut;

    for (i = 0; i <= dir_len; i++) {
      if (i == dir_len || save[i] == '/') {
        if (i - start > best_len) {
          best = start;
          best_len = i - start;
        }
        start = i + 1;
      }
    }
    if (best_len <= 1)
      break;
    cut = utf8_cut(save + best, best_len > excess ? best_len - excess : 1);
    if (cut == 0)
      cut = 1;
    while (cut < best_len && ((unsigned char) save[best + cut] & 0xC0) == 0x80)
      cut++;
    if (cut >= best_len)
      break;
    memmove(save + best + cut, save + best + best_len,
            strlen(save + best + best_len) + 1);
    dir_len -= best_len - cut;
    excess -= excess < best_len - cut ? excess : best_len - cut;
  }
}

/* What a cut keeps of a name: a dotfile's ".stem", else one character. */
static size_t save_name_keep(const char *name) {
  size_t n = 0, i;

  if (name[0] == '.')
    while (n <= MAX_EXT_LEN && name[n + 1] != '\0' && name[n + 1] != '.')
      n++;
  if (name[n] != '\0')
    n++;
  for (i = 0; i < 3 && ((unsigned char) name[n] & 0xC0) == 0x80; i++)
    n++;
  return n;
}

/* Append tail to save, cutting the name down to its head. */
static void save_append_tail(hts_buf save, const char *tail) {
  const size_t len = strlen(save.p);
  size_t room;

  assertf(strlen(tail) < save.size);
  room = save.size - 1 - strlen(tail);
  if (len > room) {
    const char *const slash = strrchr(save.p, '/');
    const size_t dir_len = slash != NULL ? (size_t) (slash - save.p) + 1 : 0;
    const size_t keep = save_name_keep(save.p + dir_len);

    if (dir_len + keep > room) {
      /* the directory alone fills save[]: shorten its longest segments */
      save.p[dir_len + keep] = '\0';
      save_trim_dirs(save.p, dir_len, dir_len + keep - room);
    }
  }
  url_savename_addtail(save, "", tail);
}

/* Append the part of name a cut keeps, when a clip left no name byte. */
static void save_append_name_head(hts_buf save, const char *name) {
  char head[MAX_EXT_LEN + 8];

  head[0] = '\0';
  strncatbuff(head, name, save_name_keep(name));
  save_append_tail(save, head);
}

/* Give save a file name when a clip left it none, or only a dotfile's dot. */
static void save_keep_clipped_name(hts_buf save, const char *name) {
  char *const slash = strrchr(save.p, '/');
  char *const last = slash != NULL ? slash + 1 : save.p;

  if (strcmp(last, ".") == 0)
    *last = '\0';
  if (*last == '\0')
    save_append_name_head(save, name);
}

/* Return the byte offset of each character of s, then strlen(s), and store
   their count in *nChars. A malformed byte is one character. NULL if out of
   memory. */
static size_t *utf8_char_offsets(const char *s, size_t *nChars) {
  const size_t size = strlen(s);
  size_t *const pos = malloct((size + 1) * sizeof(size_t));
  size_t i, n;

  if (pos == NULL)
    return NULL;
  for (i = 0, n = 0; i < size; n++) {
    const size_t len = hts_readUTF8(hts_span_at(s + i, size - i), NULL);

    pos[n] = i;
    i += len != 0 ? len : 1;
  }
  pos[n] = size;
  *nChars = n;
  return pos;
}

/* Move character k of s to byte *out and advance *out. Callers keep k
   increasing, so *out <= pos[k] and nothing unread is overwritten. */
static void utf8_keep_char(char *s, const size_t *pos, size_t k, size_t *out) {
  const size_t len = pos[k + 1] - pos[k];

  memmove(s + *out, s + pos[k], len);
  *out += len;
}

/* Is the '/'-separated segment starting at s longer than max bytes? */
static hts_boolean seg_too_long(const char *s, size_t max) {
  return strcspn(s, "/") > max ? HTS_TRUE : HTS_FALSE;
}

/* Is any segment of s longer than max bytes? */
static hts_boolean has_long_segment(const char *s, size_t max) {
  for (; !seg_too_long(s, max); s++) {
    s += strcspn(s, "/");
    if (*s == '\0')
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Where the tail a cut keeps starts: ".<hexid>.delayed" or a short ext. */
static size_t save_tail_offset(const char *save) {
  const size_t len = strlen(save);
  const char *const slash = strrchr(save, '/');
  const size_t last = slash != NULL ? (size_t) (slash - save) + 1 : 0;
  size_t p;

  if (IS_DELAYED_EXT(save)) {
    const size_t dot = len - strlen("." DELAYED_EXT);

    for (p = dot; p > last && dot - p < DELAYED_ID_MAX_DIGITS &&
                  ((save[p - 1] >= '0' && save[p - 1] <= '9') ||
                   (save[p - 1] >= 'a' && save[p - 1] <= 'f'));
         p--)
      ;
    /* a wholly-hex base, e.g. a hashed #133 name, is not a tag */
    return p > last && p < dot && save[p - 1] == '.' ? p - 1 : dot;
  }
  for (p = len; p > last && save[p - 1] != '.'; p--)
    ;
  /* #852: keep a short extension, like the ".html" the page is browsed by */
  return p > last + 1 && hts_stringLengthUTF8(save + p) <= MAX_EXT_LEN ? p - 1
                                                                       : len;
}

/* A raw '\' is a '/' as in a browser, and "%2F" a '\' that names keep. */
static void path_fold_separators(char *s) {
  char *w = s;

  while (*s != '\0') {
    if (*s == '%' && hts_ehex(s + 1) == '/') {
      *w++ = '\\';
      s += 3;
    } else {
      *w++ = *s == '\\' ? '/' : *s;
      s++;
    }
  }
  *w = '\0';
}

/* The last dot of the name part, or NULL when the name carries no extension. */
static char *name_last_dot(char *path) {
  char *lastDot = NULL;

  for (; *path != '\0'; path++) {
    if (*path == '.') {
      lastDot = path;
    } else if (*path == '/' || *path == '\\') {
      lastDot = NULL;
    }
  }
  return lastDot;
}

/* Drop the delayed-type placeholder tail when the mirror already holds the file
   the shortened name points at (#1926). HTS_TRUE when the tail was dropped. */
static hts_boolean url_savename_undelay(httrackp *opt, hts_buf save,
                                        /* "<id>.delayed", no leading dot */
                                        const char *delayed_tail) {
  char BIGSTK candidate[HTS_URLMAXSIZE * 2];
  char catbuff[CATBUFF_SIZE];
  const size_t len = strlen(save.p);
  size_t cut = 0; /* prefix to keep, 0 until a tail matches */

  /* the exact tail, so a link whose own name ends in ".<hex>" keeps it */
  if (delayed_tail != NULL && strnotempty(delayed_tail)) {
    const size_t n = strlen(delayed_tail) + 1;

    if (len > n && save.p[len - n] == '.' &&
        strcmp(save.p + len - n + 1, delayed_tail) == 0)
      cut = len - n;
  }
  if (cut == 0) {
    if (!IS_DELAYED_EXT(save.p) || len <= strlen("." DELAYED_EXT))
      return HTS_FALSE;
    cut = len - strlen("." DELAYED_EXT);
  }
  /* the copy below trusts this size, so refuse rather than clip */
  if (cut + 1 > sizeof(candidate))
    return HTS_FALSE;
  strclipbuff(candidate, cut + 1, save.p);
  /* an undelayed run names an extensionless link by type, so its copy says
     nothing about this link's name */
  if (name_last_dot(candidate) == NULL)
    return HTS_FALSE;
  /* back_add()'s on-disk resume skips HTML, its links having moved */
  if (ishtml(opt, candidate) == 1)
    return HTS_FALSE;
  /* no other path saves a name with an ending clean_ending() strips */
  if (candidate[cut - 1] == ' ' ||
      (candidate[cut - 1] == '.' && !clean_urls_keeps_chars(opt)))
    return HTS_FALSE;
  /* the placeholder passed the reserved-name check, the bare name may not */
  {
    const char *const html = StringBuff(opt->path_html_utf8);
    const size_t hlen = strlen(html);
    char BIGSTK rel[HTS_URLMAXSIZE * 2];

    if (strncmp(candidate, html, hlen) == 0) {
      strcpybuff(rel, candidate + hlen);
      url_savename_escape_reserved(HTS_BUF(rel), url_savename_host_first(opt));
      escape_kept_chars(opt, rel);
      if (strcmp(rel, candidate + hlen) != 0)
        return HTS_FALSE;
    }
  }
  if (fsize_utf8(fconv(catbuff, sizeof(catbuff), candidate)) <= 0)
    return HTS_FALSE;
  hts_log_print(opt, LOG_DEBUG,
                "engine: save-name: keeping the previous mirror's name %s "
                "instead of the placeholder %s",
                candidate, save.p);
  hts_buf_cpy(save, candidate);
  return HTS_TRUE;
}

/* Replace SAVE, a name another link holds, by the next one to try:
   index.html -> index-2.html -> index-3.html. Jump to suffix SKIP when it is
   further. Clear *REGULAR when the new name breaks the rule that the walk
   from any of its names is the same suffix sequence. Return the suffix. */
static int savename_collision_next(hts_buf save, const httrackp *opt,
                                   int max_char, int skip,
                                   hts_boolean *regular) {
  char BIGSTK tempo[HTS_URLMAXSIZE * 2];
  char suffix[16];
  const char *const dot = hts_path_ext_dot(save.p, "/\\");
  size_t stem;
  int n = 2;
  const char collisionSeparator =
      ((opt->savename_83 != HTS_SAVENAME_83_ISO9660) ? '-' : '_');

  tempo[0] = '\0';
  if (dot != NULL)
    strncatbuff(tempo, save.p, dot - save.p);
  else
    strcatbuff(tempo, save.p);

  // bump an existing -N suffix (index-2.html -> index-3.html)
  stem = hts_rtrimlen(tempo, "0123456789");
  if (stem != 0 && tempo[stem - 1] == collisionSeparator) {
    LLint v = n;

    /* a suffix too large to increment stays part of the name */
    if (tempo[stem] == '\0' ||
        hts_parse_llint(tempo + stem, NULL, 0, INT_MAX - 1, &v)) {
      n = (int) v + 1;
      tempo[stem - 1] = '\0';
    }
  }
  if (skip > n)
    n = skip;
  /* the next walk could not bump this suffix */
  if (n == INT_MAX)
    *regular = HTS_FALSE;
  // then fit the name to 8.3 if asked
  if (opt->savename_83) {
    int max;
    char *b = hts_lastcharptr(tempo);

    while ((b > tempo) && (*b != '/'))
      b--;
    if (*b == '/')
      b++;
    max = max_char - 1 - nombre_digit(n);
    /* a cut reaching the directory changes the name being numbered */
    if (max <= 0) {
      *regular = HTS_FALSE;
      max = 0; // a stored suffix of 1e7 or more would cut before b
    }
    if ((int) strlen(b) > max)
      *(b + max) = '\0'; // leave room for the suffix
  }
  // add the suffix, then the extension
  snprintf(suffix, sizeof(suffix), "%c%d", collisionSeparator, n);
  strcatbuff(tempo, suffix);
  if (dot != NULL)
    strcatbuff(tempo, dot);

  strlcpybuff(save.p, tempo, save.size);
  return n;
}

/* Does the directory PATH hold any entry? An unreadable one counts as full. */
static hts_boolean dir_has_entries(const char *path) {
  DIR *const d = opendir(path);
  const struct dirent *entry;
  hts_boolean found = HTS_FALSE;

  if (d == NULL)
    return HTS_TRUE;
  while (!found && (entry = readdir(d)) != NULL)
    found = strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0
                ? HTS_TRUE
                : HTS_FALSE;
  closedir(d);
  return found;
}

/* Is SAVE a folder of a saved link, or a non-empty one on disk? A file there
   would fail, but filecreate() removes an empty directory. */
static hts_boolean savename_is_dir(const hash_struct *hash, const char *save) {
  STRUCT_STAT st;

  return hash_savename_is_folder(hash, save) ||
                 (STAT(save, &st) == 0 && S_ISDIR(st.st_mode) &&
                  dir_has_entries(save))
             ? HTS_TRUE
             : HTS_FALSE;
}

/* Is SAVE another link's name, or a folder a file cannot replace? */
static hts_boolean savename_blocked(const hash_struct *hash, const char *save) {
  return hash_savename_taken(hash, save) || savename_is_dir(hash, save);
}

/* Is the folder of SAVE ending at AT, whose name folds to H, a link's file? */
static hts_boolean savename_dir_is_file(const hash_struct *hash, hts_buf save,
                                        size_t at, uint64_t h) {
  hts_boolean taken;

  if (!hash_savename_may_exist(hash, h))
    return HTS_FALSE;
  save.p[at] = '\0';
  taken = hash_savename_taken(hash, save.p);
  save.p[at] = '/';
  return taken;
}

/* Add '_' to each folder of SAVE, from FROM on, that is another link's file,
   so structcheck() never moves that file aside to make room. */
static void savename_escape_file_dirs(hts_buf save, const hash_struct *hash,
                                      size_t from) {
  uint64_t hstart =
      hash_savename_fold(HASH_SAVENAME_SEED, hts_span_at(save.p, from));
  uint64_t h;
  size_t start = from, i;

  for (i = from; save.p[i] != '\0'; i++) {
    int tries;

    if (save.p[i] != '/')
      continue;
    /* fold whole parts, as a code point never holds a '/' */
    h = hash_savename_fold(hstart, hts_span_at(save.p + start, i - start));
    for (tries = 0; savename_dir_is_file(hash, save, i, h); tries++) {
      /* a name no '_' frees joins the next part */
      if (tries == 8) {
        save.p[i] = '_';
        break;
      }
      escapeNameAt(save, save.p + start, i - start);
      i = (size_t) (strchr(save.p + start, '/') - save.p);
      h = hash_savename_fold(hstart, hts_span_at(save.p + start, i - start));
    }
    if (save.p[i] == '/') {
      start = i + 1;
      hstart = hash_savename_fold(h, hts_span_of("/"));
    }
  }
}

/* Walk the collision names from SAVE, skipping names an earlier walk found
   taken, until one is free, which then lands in SAVE. An irregular step, one
   onto suffix INT_MAX or an 8.3 cut, also ends the walk, clearing *REGULAR and
   leaving the unprobed name it made in SAVE. Set *LAST to the suffix of the
   last regular step. Return how many regular steps were made. */
static int savename_walk(hts_buf save, const httrackp *opt, hash_struct *hash,
                         int max_char, char kind, int *last,
                         hts_boolean *regular) {
  int steps = 0;

  *regular = HTS_TRUE;
  for (;;) {
    int n;

    hash->savename_probes++;
    if (!savename_blocked(hash, save.p))
      break;
    n = savename_collision_next(
        save, opt, max_char, hash_savename_next(hash, kind, save.p), regular);
    if (!*regular)
      break;
    *last = n;
    steps++;
  }
  return steps;
}

/* Sets ext from the user's --assume type for fil. Did it find one? */
static hts_boolean user_mime_ext(httrackp *opt, const char *fil, hts_buf ext) {
  char BIGSTK mime[1024];

  mime[0] = ext.p[0] = '\0';
  /* mime stays empty unless a rule gives a type */
  (void) !get_userhttptype(opt, HTS_BUF(mime), fil);
  return strnotempty(mime) && give_mimext(ext, mime) ? HTS_TRUE : HTS_FALSE;
}

/* Appends the host directory, without "www." in 8-3 mode. */
static void add_host_dir(lien_adrfilsave *const afs, const httrackp *opt,
                         const char *host, int max_char) {
  if (!opt->savename_83) {
    /* no crawled host is longer, and the type's directories still fit */
    strlncatbuff(afs->save, host, sizeof(afs->save), HTS_URLMAXSIZE);
  } else if (strlen(host) > 4 && hts_starts_with_ci(host, "www.")) {
    hts_appendStringUTF8(HTS_BUF(afs->save), host + 4, max_char);
  } else {
    hts_appendStringUTF8(HTS_BUF(afs->save), host, max_char);
  }
}

/* A savename_type -1 template run: its appends clip, never abort (#1295).
   Template parts go in through tail and save_append_tail() in one run, so
   ".html" keeps its dot. */
typedef struct tmpl_out {
  hts_buf save;
  hts_buf tail;
  hts_boolean clipped; /* set when a tmpl_addn() was cut short */
} tmpl_out;

static void tmpl_flush(tmpl_out *t) {
  if (t->tail.p[0] != '\0') {
    save_append_tail(t->save, t->tail.p);
    t->tail.p[0] = '\0';
  }
}

/* Append at most n characters of s to the name, after the pending tail. */
static void tmpl_addn(tmpl_out *t, const char *s, size_t n) {
  tmpl_flush(t);
  if (!tmpl_catn(t->save, s, n))
    t->clipped = HTS_TRUE;
}

static void tmpl_add(tmpl_out *t, const char *s) { tmpl_addn(t, s, SIZE_MAX); }

/* Template text goes to the tail, so a later cut keeps it. */
static void tmpl_tailn(tmpl_out *t, const char *s, size_t n) {
  tmpl_catn(t->tail, s, n);
}

static void tmpl_tail(tmpl_out *t, const char *s) {
  tmpl_tailn(t, s, SIZE_MAX);
}

static void tmpl_tailc(tmpl_out *t, char c) {
  const char s[2] = {c, '\0'};

  tmpl_tailn(t, s, 1);
}

/* Add ext cut to three bytes, ending in '_' when the cut alone made a
   non-page a page extension ("html5" -> "ht_"). */
static void tmpl_tail_short_ext(tmpl_out *t, const char *ext,
                                hts_boolean page_type) {
  const hts_span full = hts_span_of(ext);
  const hts_span cut = {ext, full.len < 3 ? full.len : 3};

  if (!page_type && ishtml_ext(cut) == 1 && ishtml_ext(full) != 1) {
    tmpl_tailn(t, ext, 2);
    tmpl_tailc(t, '_');
  } else {
    tmpl_tailn(t, ext, 3);
  }
}

/* Indexes protocol_str[] in url_savename(). */
typedef enum save_protocol {
  PROTOCOL_HTTP,
  PROTOCOL_HTTPS,
  PROTOCOL_FTP,
  PROTOCOL_FILE,
  PROTOCOL_UNKNOWN
} save_protocol;

/* The host to save under, IDNA-decoded when it fits. Free *idna after use. */
static const char *save_host(save_protocol protocol, const char *print_adr,
                             char **idna) {
  *idna = (protocol == PROTOCOL_HTTP || protocol == PROTOCOL_HTTPS) &&
                  hts_isStringIDNA(hts_span_of(print_adr))
              ? hts_convertStringIDNAToUTF8(hts_span_of(print_adr))
              : NULL;
  /* Punycode can quadruple the host, and a clipped one names another host,
     so an over-long decode keeps the ASCII form. The bound is the pre-IDNA
     one and not the save buffer, which still has a path to append. */
  if (*idna != NULL && strlen(*idna) < HTS_URLMAXSIZE)
    return *idna;
  return protocol == PROTOCOL_FILE ? "file" : print_adr;
}

/* Append the standard file name of nom_pos, shortening the directories. */
static void add_standard_name(lien_adrfilsave *const afs, const char *dot_pos,
                              const char *nom_pos, const char *fil_complete) {
  char BIGSTK buff[HTS_URLMAXSIZE * 2];
  char BIGSTK tail[HTS_URLMAXSIZE * 2];
  size_t len, need;

  standard_name(HTS_BUF(buff), dot_pos, nom_pos, fil_complete, 0);
  strcpybuff(tail, buff + save_tail_offset(buff));
  len = strlen(afs->save);
  need = save_name_keep(buff) + strlen(tail) + 1;
  /* the name head a cut keeps and the tail must fit: shorten the dirs */
  if (len + need > sizeof(afs->save))
    save_trim_dirs(afs->save, len, len + need - sizeof(afs->save));
  if (tail[0] != '\0')
    buff[strlen(buff) - strlen(tail)] = '\0';
  else /* sized: a long extension is dropped before the name */
    standard_name(hts_buf_at(buff, sizeof(afs->save) - strlen(afs->save)),
                  dot_pos, nom_pos, fil_complete, 0);
  url_savename_addstr(HTS_BUF(afs->save), buff);
  save_append_tail(HTS_BUF(afs->save), tail);
}

/* Does this update ask the server for each cached link's type (-%D0)? */
static hts_boolean cache_update_asks_type(const httrackp *opt) {
  return opt->cache == HTS_CACHE_TEST_UPDATE && !opt->delayed_cached;
}

hts_boolean hts_placeholder_awaits_type(const httrackp *opt, const char *save) {
  return cache_update_asks_type(opt) && IS_DELAYED_EXT(save);
}

/* url_savename_try() result: a challenge paused the type probe, so ask again.
 */
#define URL_SAVENAME_REPROBE 1

/* Does the --clean-urls layout rule save this page as a folder? It does for a
   2xx HTML page whose last segment has no page extension and whose name path
   hash_fil keeps no query after -%g. */
static hts_boolean clean_urls_folds(const httrackp *opt, const char *hash_fil,
                                    const char *fil, int ext_chg,
                                    const char *ext, int resolved_status) {
  const char *dot;

  if (!opt->clean_urls || !HTTP_IS_OK(resolved_status) || ext_chg != 1 ||
      hts_strcasecmp(ext, "html") != 0 || strchr(hash_fil, '?') != NULL)
    return HTS_FALSE;
  dot = hts_path_ext_dot(fil, "/");
  if (dot != NULL) {
    const hts_span seg_ext = hts_span_of(dot + 1);

    if (ishtml_ext(seg_ext) == 1 || is_dyntype(seg_ext))
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Is the name free, or held by the source of the redirect chain being named?
   --clean-urls then gives the chain one name. */
static hts_boolean savename_free_for_chain(const httrackp *opt, int holder,
                                           const lien_adrfil *former) {
  if (holder < 0)
    return HTS_TRUE;
  return opt->clean_urls && former != NULL &&
         strcmp(heap_at(opt, holder)->adr, former->adr) == 0 &&
         strcmp(heap_at(opt, holder)->fil, former->fil) == 0;
}

// Build the local save name (save) from adr/fil; renames on collision
// (e.g. INDEX.HTML vs index.html).
// url_only names it from the URL and headers alone, with no cache read,
// collision rename or --clean-urls warning.
static int url_savename_try(lien_adrfilsave *const afs,
                            lien_adrfil *const former, const char *referer_adr,
                            const char *referer_fil, httrackp *opt,
                            struct_back *sback, cache_back *cache,
                            hash_struct *hash, int ptr, int numero_passe,
                            const lien_back *headers, hts_boolean url_only) {
  char catbuff[CATBUFF_SIZE];
  const int is_redirect = headers != NULL && HTTP_IS_REDIRECT(headers->r.statuscode);
  const char *mime_type = headers != NULL && !is_redirect ? headers->r.contenttype : NULL;
  /*const char* mime_type = ( headers && HTTP_IS_OK(headers->r.statuscode) ) ?
   * headers->r.contenttype : NULL; */

  /* */
  char BIGSTK fil[HTS_URLMAXSIZE * 2];       /* ="" */

  const char *const adr_complete = hts_host_alias_fold(opt, &afs->af);
  const char *const fil_complete = afs->af.fil;

  char BIGSTK normfil_[HTS_URLMAXSIZE * 2];

  static const char *const protocol_str[] = {"http", "https", "ftp", "file",
                                             "unknown"};
  save_protocol protocol = PROTOCOL_HTTP;
  const char *const adr = jump_identification_const(adr_complete);
  // copy of fil, used for lookups (see urlhack)
  const char *normfil = fil_complete;
  const char *hash_fil;
  /* query keys to strip for this URL (NULL = none); decoupled from urlhack */
  char BIGSTK stripkeys[HTS_URLMAXSIZE];
  const char *const strip_rules = hts_strip_query_rules(opt);
  const char *const strip =
      strip_rules != NULL ? hts_query_strip_keys(strip_rules, adr, fil_complete,
                                                 HTS_BUF(stripkeys))
                          : NULL;
  char BIGSTK host_buf[HTS_URLMAXSIZE * 2];
  const char *const print_adr =
      clean_urls_host(opt, HTS_BUF(host_buf), adr_jump_protocol(adr));
  char BIGSTK url_path[HTS_URLMAXSIZE * 2]; /* decoded, for --clean-urls */
  const char *start_pos = NULL, *nom_pos = NULL, *dot_pos = NULL;     // Position nom et point

  // pour changement d'extension ou de nom (content-disposition)
  int ext_chg = 0, ext_chg_delayed = 0;
  /* the reply's type, for a name left with no extension; empty if unknown */
  char named_type[HTS_MIMETYPE_SIZE] = "";
  /* status of the reply that gave the type; 0 when no reply did */
  int resolved_status = 0;
  hts_boolean mime_refused = HTS_FALSE;
  /* -%D0 dropped the cache entry to wait for the server's type */
  hts_boolean type_unconfirmed = HTS_FALSE;
  /* the reply that gave the type declared a page */
  hts_boolean page_type = HTS_FALSE;
  int is_html = 0;
  /* the name ended in a page extension before the cleanup and cut passes */
  hts_boolean was_page;
  char ext[256];
  int max_char = 0;

  //CLEAR
  fil[0] = ext[0] = '\0';
  afs->save[0] = '\0';

  /* 8-3 ? */
  switch (opt->savename_83) {
  case HTS_SAVENAME_83_DOS: // 8-3
    max_char = 8;
    break;
  case HTS_SAVENAME_83_ISO9660: // Level 2 File names may be up to 31
                                // characters.
    max_char = 31;
    break;
  default:
    max_char = 8;
    break;
  }

  // normalize the URL:
  // foo.com/bar//foobar -> foo.com/bar/foobar
  if (opt->urlhack) {
    // honor the per-feature negatives like htshash.c
    normfil =
        fil_normalized_filtered_ex(fil_complete, normfil_, strip,
                                   !opt->no_slash_dedup, !opt->no_query_dedup);
  } else {
    // strip applies even with urlhack off, but // and query-sort do not, to
    // match the key the URL was stored with
    if (strip != NULL)
      normfil = fil_normalized_filtered_ex(fil_complete, normfil_, strip, 0, 0);
  }
  /* fil whose query hashes into the name: the stripped one once -%g emptied
     the query (#2785) */
  hash_fil =
      strip != NULL && strchr(normfil, '?') == NULL ? normfil : fil_complete;

  if (adr_scheme_is(adr_complete, "https")) {
    protocol = PROTOCOL_HTTPS;
  } else if (adr_scheme_is(adr_complete, "ftp")) {
    protocol = PROTOCOL_FTP;
  } else if (adr_scheme_is(adr_complete, "file")) {
    protocol = PROTOCOL_FILE;
  } else {
    protocol = PROTOCOL_HTTP;
  }

  // court-circuit pour lien primaire
  if (strnotempty(adr) == 0) {
    if (strcmp(fil_complete, "primary") == 0) {
      strcatbuff(afs->save, "primary.html");
      return 0;
    }
  }

  // vérifier que le nom n'a pas déja été calculé (si oui le renvoyer tel que)
  // vérifier que le nom n'est pas déja pris...
  // NOTE: si on cherche /toto/ et que /toto est trouvé on le prend (et réciproquqment) ** // **
  if (opt->liens != NULL) {
    int i;

    /* The hash strips the login itself, and a second strip can change the
       host ("x@https:abc"), so pass the address as it was stored. */
    i = hash_read(hash, adr_complete, normfil, HASH_STRUCT_ADR_PATH);
    /* the mark is inherited, so a record that got a name of its own keeps it */
    if (i >= 0 && (!heap_at(opt, i)->unnamed_move ||
                   strnotempty(heap_at(opt, i)->sav))) { // ok, trouvé
      strcpybuff(afs->save, heap_at(opt, i)->sav);
      return 0;
    }
    /* the address before a redirect */
    i = hash_read(hash, adr_complete, normfil, HASH_STRUCT_ORIGINAL_ADR_PATH);
    if (i >= 0) {               // ok, trouvé
      // copier location moved!
      strcpybuff(afs->af.adr, heap_at(opt, i)->adr);
      strcpybuff(afs->af.fil, heap_at(opt, i)->fil);
      // et save
      strcpybuff(
          afs->save,
          heap_at(opt, i)->sav); // copier (formé à partir du nouveau lien!)
      return 0;
    }
    // look up the other form, with or without the trailing /, in former
    {
      char BIGSTK fil_complete_patche[HTS_URLMAXSIZE * 2];

      strcpybuff(fil_complete_patche, normfil);
      // a full-length path has no room for the /
      if (!hts_striplastchar(fil_complete_patche, '/'))
        (void) !hts_buf_try_cat(HTS_BUF(fil_complete_patche), "/");
      i = hash_read(hash, adr_complete, fil_complete_patche,
                    HASH_STRUCT_ORIGINAL_ADR_PATH); // table 2: former adr+fil
      if (i >= 0) {
        // écraser fil et adr (pas former->fil?????)
        strcpybuff(afs->af.adr, heap_at(opt, i)->adr);
        strcpybuff(afs->af.fil, heap_at(opt, i)->fil);
        // écrire save
        strcpybuff(afs->save, heap_at(opt, i)->sav);
        return 0;
      }
    }
    // a failed script guess holds its URLs as a recorded link would
    {
      const hts_guess_miss *const miss =
          hash_guess_miss(hash, adr_complete, normfil);

      if (miss != NULL) {
        afs->af = miss->afs.af;
        strcpybuff(afs->save, miss->afs.save);
        return 0;
      }
    }
  }
  // vérifier la non présence de paramètres dans le nom de fichier
  // si il y en a, les supprimer (ex: truc.cgi?subj=aspirateur)
  // néanmoins, gardé pour vérifier la non duplication (voir après)
  {
    char *a;

    a = strchr(fil_complete, '?');
    if (a != NULL) {
      strncatbuff(fil, fil_complete, a - fil_complete);
    } else {
      strcpybuff(fil, fil_complete);
    }
  }

  path_fold_separators(fil);
  // decode remaining % (normally not necessary; already done in htsparse.c)
  // this will NOT decode buggy %xx (ie. not UTF-8) ones
  if (hts_unescapeUrl(fil, HTS_BUF(catbuff)) == 0) {
    strcpybuff(fil, catbuff);
  } else {
    hts_log_print(opt, LOG_WARNING,
      "could not URL-decode string '%s'", fil);
  }
  strcpybuff(url_path, fil);

  /* replace shtml to html.. */
  /* HARD delays every type, except one the user pinned with --assume: honor it
     immediately (ishtml() consults the user type), no delayed name (#56) */
  if (opt->savename_delayed == HTS_SAVENAME_DELAYED_HARD &&
      !is_userknowntype(opt, fil))
    is_html = -1;               /* ALWAYS delay type */
  else
    is_html = ishtml(opt, fil);
  switch (is_html) {            /* .html,.shtml,.. */
  case 1: {
    static const char *const html_htm[] = {HTS_SPAN_WORDS("html", "htm")};

    if (hts_span_index_ci(hts_fil_ext(fil), html_htm) < 0) {
      strcpybuff(ext, "html");
      ext_chg = 1;
    }
  } break;
  case 0:
    if (!strnotempty(ext)) {
      if (is_userknowntype(opt, fil) && // mime known by user
          user_mime_ext(opt, fil, HTS_BUF(ext))) {
        ext_chg = 1;
      }
    }
    break;
  }

  // si option check_type activée
  if (is_html < 0 && opt->check_type && !ext_chg) {
    if (protocol != PROTOCOL_FILE
        && protocol != PROTOCOL_FTP
      ) {
      // tester type avec requète HEAD si on ne connait pas le type du fichier
      if (!((opt->check_type == 1) &&
            (hts_lastchar(fil) == '/'))) // slash doit être html?
        if (opt->savename_delayed == HTS_SAVENAME_DELAYED_HARD ||
            ishtml(opt, fil) < 0) { // unsure whether it's html or a file
          // lire dans le cache
          char BIGSTK previous_save[HTS_URLMAXSIZE * 2];
          htsblk r;

          previous_save[0] = '\0';
          if (cache != NULL)
            /* Read under the link's own key, which back_add() and the
               cache use. */
            r = cache_read_including_broken(
                opt, cache, adr_complete, fil_complete, HTS_BUF(previous_save),
                hts_buf_none()); // test only
          else { // url_savename_page(): its own reply gives the type
            memset(&r, 0, sizeof(r));
            r.statuscode = -1;
          }
          /* -%D0 takes the cached type only once the link's own 2xx reply
             confirms it, so a redirect's reply never does */
          if (r.statuscode != -1 && cache_update_asks_type(opt) &&
              (headers == NULL || !HTTP_IS_OK(headers->r.statuscode) ||
               hts_strcasecmp(r.contenttype, headers->r.contenttype) != 0)) {
            r.statuscode = -1;
            type_unconfirmed = HTS_TRUE;
          }
          /* An error page's type is not the file's, so wait for the new reply,
             unless -C1 or a stop serves that error page as the copy. */
          if (cache != NULL && r.statuscode != -1 &&
              HTTP_IS_ERROR(r.statuscode) &&
              cache->type != HTS_CACHE_PRIORITY &&
              !hts_load_acquire_int(&opt->state.stop))
            r.statuscode = -1;

          /* A cached type a -mime: filter refuses keeps the placeholder, so
             hts_wait_delayed() applies the filter as a fresh crawl does, and
             reports the refusal to --events: -1 keeps this test silent. */
          mime_refused = r.statuscode != -1 && strnotempty(r.contenttype) &&
                         opt->filters.filters != NULL && // -#C sets none
                         hts_acceptmime(opt, -1, adr, fil, r.contenttype) == 1;
          if (r.statuscode != -1 && !mime_refused) {
            hts_log_print(opt, LOG_DEBUG, "Testing link type (from cache) %s%s",
                          adr_nologin(opt, adr_complete), fil_complete);
            if (!HTTP_IS_REDIRECT(r.statuscode)) {
              const sniff_src src = {sback, NULL, adr_complete, fil_complete,
                                     previous_save};

              resolved_status = r.statuscode;
              strcpybuff(named_type, r.contenttype);
              page_type = is_html_mime_type(r.contenttype);
              ext_chg = resolve_extension(opt, &src, r.cdispo, r.contenttype,
                                          fil, HTS_BUF(ext));
            }
          } else if (opt->savename_delayed != HTS_SAVENAME_DELAYED_HARD &&
                     is_userknowntype(opt, fil)) { /* PATCH BY BRIAN SCHRÖDER.
                              Lookup mimetype not only by extension,
                              but also by filename */
            /* "foo.cgi => text/html" saves foo.cgi as ".html" */
            if (user_mime_ext(opt, fil, HTS_BUF(ext))) {
              ext_chg = 1;
            }
          }
          // A stop refuses a new probe, but known headers still name the file.
          else if (opt->savename_delayed != HTS_SAVENAME_DELAYED_NONE &&
                   (mime_type != NULL ||
                    !hts_load_acquire_int(&opt->state.stop))) {
            // Check if the file is ready in backing.
            if (headers != NULL && back_holds_transfer(headers) &&
                !is_redirect) {
              const sniff_src src = {sback, headers, adr_complete, fil_complete,
                                     NULL};

              resolved_status = headers->r.statuscode;
              strcpybuff(named_type, headers->r.contenttype);
              page_type = is_html_mime_type(headers->r.contenttype);
              ext_chg = resolve_extension(opt, &src, headers->r.cdispo,
                                          headers->r.contenttype,
                                          headers->url_fil, HTS_BUF(ext));
            } else if (mime_type != NULL) {
              resolved_status = headers->r.statuscode;
              strcpybuff(named_type, mime_type);
              page_type = is_html_mime_type(mime_type);
              ext[0] = '\0';
              if (*mime_type &&
                  !browser_ext_replaces(HTS_BUF(ext), mime_type,
                                        hts_span_at(NULL, 0), fil))
                ext[0] = '\0';
              if (strnotempty(ext)) {
                char mime_from_file[128];

                mime_from_file[0] = 0;
                get_httptype_sized(opt, mime_from_file, sizeof(mime_from_file),
                                   fil, 1);
                if (url_path_is_dir(fil)) { /* index.html is no type's */
                  ext_chg = 1;
                } else if (!strnotempty(mime_from_file) ||
                           hts_strcasecmp(mime_type, mime_from_file) !=
                               0) { /* different mime for this type */
                  /* type change not forbidden (or no extension at all) */
                  if (!may_unknown2(opt, mime_type, fil)) {
                    ext_chg = 1;
                  }
                } else {
                  ext_chg = 0;
                }
              }
            } else {
              /* Avoid collisions (no collisionning detection) */
              hts_buf_printf_clip(HTS_BUF(ext), "%x.%s", opt->state.delayedId++,
                                  DELAYED_EXT);
              ext_chg = 1;
              ext_chg_delayed = 1;      /* due to naming system */
            }
          }
          // not in the cache: probe the type with a request
          // no backing to probe with: -#C names offline (#1393)
          else if (sback != NULL) {
            //
            int hihp = opt->state._hts_in_html_parsing;
            int has_been_moved = 0;
            hts_boolean refused_hop = HTS_FALSE;
            lien_adrfil current;
            const char *rule;

            /* before the wait a pause holds */
            hts_control_queued(opt, adr_complete, fil_complete);
            /* Wait for an available test slot, honoring the connection limits
             */
            if (!hts_wait_available_socket(sback, opt, cache, ptr))
              return -1;

            /* Rock'in */
            current.adr[0] = current.fil[0] = '\0';
            opt->state._hts_in_html_parsing = 2;        // test
            hts_log_print(opt, LOG_DEBUG, "Testing link type %s%s",
                          adr_nologin(opt, adr_complete), fil_complete);
            strcpybuff(current.adr, adr_complete);
            strcpybuff(current.fil, fil_complete);
            // ajouter dans le backing le fichier en mode test
            // savename: rien car en mode test
            if (hts_is_exiting(opt)) {
              /* an exit names the link untested rather than probe it */
            } else if (hts_control_refusing_rule(opt, adr_complete,
                                                 fil_complete) != NULL) {
              /* a rule set during that wait refuses it: the caller drops it */
            } else if (back_add(sback, opt, cache, current.adr, current.fil,
                                BACK_ADD_TEST, referer_adr, referer_fil, 1,
                                HTS_FALSE, HTS_FALSE, NULL) != -1) {
              int b;

              b = back_index(opt, sback, current.adr, current.fil, BACK_ADD_TEST);
              if (b >= 0) {
                lien_back *const back = sback->lnk;
                int stop_looping = 0;
                int petits_tours = 0;
                int get_test_request = 0;       // en cas de bouclage sur soi même avec HEAD, tester avec GET.. parfois c'est la cause des problèmes

                do {
                  // temps à attendre, et remplir autant que l'on peut le cache (backing)
                  if (back_in_flight(&back[b])) {
                    back_wait(sback, opt, cache, 0);
                  }
                  if (ptr >= 0) {
                    back_fillmax(sback, opt, cache, ptr, numero_passe);
                  }
                  /* hts_is_exiting() below acts on a request */
                  (void) !hts_poll_abort_request(opt);
                  if (!hts_loop_tick(sback, opt, b, ptr)) {
                    hts_note_stop(&opt->state.exit_xh);
                    back_delete(opt, cache, sback, b);
                    opt->state._hts_in_html_parsing = hihp;
                    return -1;
                  } else if (hts_take_skip(opt) || !back_checkmirror(opt) ||
                             hts_is_exiting(opt)) { // cancel parsing, or exit
                    back_delete(opt, cache, sback, b);  // cancel test
                    stop_looping = 1;
                  }
                  // traitement des 304,303..
                  if (!back_in_flight(&back[b])) {
                    if (HTTP_IS_REDIRECT(back[b].r.statuscode)) {       // agh moved.. un tit tour de plus
                      if ((petits_tours < 5) && former != NULL) { // on va pas tourner en rond non plus!
                        if (strnotempty(back[b].r.location)) {    // location existe!
                          char BIGSTK mov_url[HTS_URLMAXSIZE * 2];
                          lien_adrfil moved;
                          mov_url[0] = moved.adr[0] = moved.fil[0] = '\0';
                          //
                          strcpybuff(mov_url, back[b].r.location);      // copier URL
                          url_drop_fragment(mov_url);
                          if (ident_url_relatif
                              (mov_url, current.adr, current.fil, &moved) >= 0) {
                            // si non bouclage sur soi même, ou si test avec GET non testé
                            if ((strcmp(moved.adr, current.adr))
                                || (strcmp(moved.fil, current.fil))
                                || (get_test_request == 0)) {
                              // bouclage?
                              if ((!strcmp(moved.adr, current.adr))
                                  && (!strcmp(moved.fil, current.fil)))
                                get_test_request = 1;   // faire requète avec GET

                              if (strcmp(moved.adr, current.adr) != 0 ||
                                  strcmp(moved.fil, current.fil) != 0)
                                hts_manifest_hop(opt, ptr, current.adr,
                                                 current.fil, &back[b].r,
                                                 moved.adr, moved.fil);
                              // recopier former->adr/fil?
                              if (former != NULL) {
                                if (strnotempty(former->adr) == 0) {     // Pas déja noté
                                  strcpybuff(former->adr, current.adr);
                                  strcpybuff(former->fil, current.fil);
                                }
                              }
                              // check explicit forbidden - don't follow 3xx in this case
                              {
                                int set_prio_to = 0;
                                const hts_boolean refused =
                                    hts_acceptlink(opt, ptr, moved.adr,
                                                   moved.fil, NULL, NULL,
                                                   HTS_FALSE, &set_prio_to,
                                                   NULL) == 1 ||
                                    hts_robots_refuse_unread(
                                        opt, sback, cache, ptr, numero_passe,
                                        moved.adr, moved.fil);

                                /* a Skip in its robots.txt wait */
                                if (hts_take_skip(opt)) {
                                  back_delete(opt, cache, sback, b);
                                  mov_url[0] = '\0';
                                  stop_looping = 1;
                                } else if (refused || hts_run_is_ending(opt)) {
                                  /* forbidden, or the run is stopping */
                                  has_been_moved = 1;
                                  refused_hop = HTS_TRUE;
                                  back_maydelete(opt, cache, sback, b); // ok
                                  strcpybuff(current.adr, moved.adr);
                                  strcpybuff(current.fil, moved.fil);
                                  mov_url[0] = '\0';
                                  stop_looping = 1;
                                }
                              }

                              // ftp: stop!
                              if (hts_starts_with_ci(mov_url, "ftp://")) {
                                has_been_moved = 1;
                                back_maydelete(opt, cache, sback, b);   // ok
                                strcpybuff(current.adr, moved.adr);
                                strcpybuff(current.fil, moved.fil);
                                stop_looping = 1;
                              } else if (*mov_url) {
                                const char *methode;

                                if (!get_test_request)
                                  methode = BACK_ADD_TEST;      // tester avec HEAD
                                else {
                                  methode = BACK_ADD_TEST2;     // tester avec GET
                                  hts_log_print(opt, LOG_WARNING,
                                                "Loop with HEAD request "
                                                "(during prefetch) at %s%s",
                                                adr_nologin(opt, current.adr),
                                                current.fil);
                                }
                                hts_control_queued(opt, moved.adr, moved.fil);
                                if (!hts_wait_available_socket(sback, opt,
                                                               cache, ptr)) {
                                  back_maydelete(opt, cache, sback, b);
                                  opt->state._hts_in_html_parsing = hihp;
                                  return -1;
                                }
                                /* as a forbidden target, for the caller */
                                if ((rule = hts_control_refusing_rule(
                                         opt, moved.adr, moved.fil)) != NULL) {
                                  hts_link_refused(opt, ptr, moved.adr,
                                                   moved.fil,
                                                   HTS_REFUSAL_FILTER, rule);
                                  has_been_moved = 1;
                                  back_maydelete(opt, cache, sback, b);
                                  strcpybuff(current.adr, moved.adr);
                                  strcpybuff(current.fil, moved.fil);
                                  stop_looping = 1;
                                } else if (back_add(sback, opt, cache,
                                                    moved.adr, moved.fil,
                                                    methode, referer_adr,
                                                    referer_fil, 1, HTS_FALSE,
                                                    HTS_FALSE,
                                                    NULL) != -1) { // OK
                                  hts_log_print(
                                      opt, LOG_DEBUG,
                                      "(during prefetch) %s (%d) to link %s at "
                                      "%s%s",
                                      back[b].r.msg, back[b].r.statuscode,
                                      url_nologin(opt, back[b].r.location),
                                      adr_nologin(opt, current.adr),
                                      current.fil);

                                  // libérer emplacement backing actuel et attendre le prochain
                                  back_maydelete(opt, cache, sback, b);
                                  strcpybuff(current.adr, moved.adr);
                                  strcpybuff(current.fil, moved.fil);
                                  b =
                                    back_index(opt, sback, current.adr, current.fil,
                                               methode);
                                  if (!get_test_request)
                                    has_been_moved = 1; // sinon ne pas forcer has_been_moved car non déplacé
                                  petits_tours++;
                                  //
                                } else { // sinon on fait rien et on s'en va..
                                         // (ftp etc)
                                  hts_log_print(opt, LOG_DEBUG,
                                                "Warning: Savename redirect "
                                                "backing error at %s%s",
                                                adr_nologin(opt, moved.adr),
                                                moved.fil);
                                }
                              }
                            } else {
                              hts_log_print(
                                  opt, LOG_WARNING,
                                  "Unable to test %s%s (loop to same filename)",
                                  adr_nologin(opt, adr_complete), fil_complete);
                            }

                          }
                        }
                      } else {  // arrêter les frais
                        hts_log_print(
                            opt, LOG_WARNING, "Unable to test %s%s (loop)",
                            adr_nologin(opt, adr_complete), fil_complete);
                      }
                    }           // ok, leaving
                  }
                } while (!stop_looping && back_is_live(back_status(&back[b])));

                /* The hook paused on a challenge, whose MIME type must not
                   name the file: the caller probes again after the resume. */
                if (back[b].r.statuscode == STATUSCODE_CHALLENGE) {
                  back_maydelete(opt, cache, sback, b);
                  opt->state._hts_in_html_parsing = hihp;
                  return URL_SAVENAME_REPROBE;
                }

                /* a 401's type must not name the file: probe with the login */
                if (hts_file_login_for_401(opt, &back[b].r, current.adr,
                                           current.fil)) {
                  back_maydelete(opt, cache, sback, b);
                  cache_forget_test(cache, current.adr, current.fil);
                  opt->state._hts_in_html_parsing = hihp;
                  return URL_SAVENAME_REPROBE;
                }

                // Si non déplacé, forcer type?
                if (!has_been_moved) {
                  if (back[b].r.statuscode != -10) {    // erreur
                    if (strnotempty(back[b].r.contenttype) == 0)
                      strcpybuff(back[b].r.contenttype,
                                 HTS_UNKNOWN_MIME); // no declared type
                    // Finalement on, renvoie un erreur, pour ne toucher à rien dans le code
                    // libérer emplacement backing
                  }

                  // no error: change the type?
                  resolved_status = back[b].r.statuscode;
                  strcpybuff(named_type, back[b].r.contenttype);
                  page_type = is_html_mime_type(back[b].r.contenttype);
                  ext_chg = resolve_extension(opt, NULL, back[b].r.cdispo,
                                              back[b].r.contenttype,
                                              back[b].url_fil, HTS_BUF(ext));
                }
                // FIN Si non déplacé, forcer type?

                // libérer emplacement backing
                back_maydelete(opt, cache, sback, b);

                // --- --- ---
                // oops, a été déplacé.. on recalcule en récursif (osons!)
                if (has_been_moved) {
                  // copier adr, fil (optionnel, mais sinon marche pas pour le rip)
                  strcpybuff(afs->af.adr, current.adr);
                  strcpybuff(afs->af.fil, current.fil);
                  // copier adr, fil

                  /* the target's own test must see the caller's phase */
                  opt->state._hts_in_html_parsing = hihp;
                  /* a refused target is named without probing it */
                  return url_savename(afs, NULL, referer_adr, referer_fil, opt,
                                      refused_hop ? NULL : sback, cache, hash,
                                      ptr, numero_passe, NULL);
                }
                // --- --- ---

              }

            } else {
              printf("PANIC! : Savename Crash adding error, unexpected error "
                     "found.. [%d]\n",
                     __LINE__);
              hts_log_print(opt, LOG_ERROR,
                            "Unexpected savename backing error at %s%s",
                            adr_nologin(opt, adr), fil_complete);
            }
            // restaurer
            opt->state._hts_in_html_parsing = hihp;
          } // caché?
        }
    }
  }

  // - - - DEBUT NOMMAGE - - -

  // under --clean-urls a page becomes a folder holding index.html
  if (clean_urls_folds(opt, hash_fil, fil, ext_chg, ext, resolved_status))
    (void) !hts_buf_try_cat(HTS_BUF(fil), "/");
  // a directory URL gets a default file name
  if (hts_lastchar(fil) == '/') {
    if (!hts_starts_with_ci(adr_complete, "ftp://")) {
      save_append_tail(HTS_BUF(fil), DEFAULT_HTML);
    } else {
      // the transfer's own test: -%f0 fetches a raw text listing beside -P
      if (hts_connects_direct(opt, adr_complete))
        save_append_tail(HTS_BUF(fil), DEFAULT_FTP);
      else // the proxy's page
        save_append_tail(HTS_BUF(fil), DEFAULT_HTML);
    }
  }
  // Change the extension? e.g. php3 saved as html, cgi as html or gif/xbm
  // depending on the resolved type.
  if (ext_chg && !opt->no_type_change) {
    char *a = hts_lastcharptr(fil);

    if ((opt->debug > 1) && (opt->log != NULL)) {
      if (ext_chg == 1)
        hts_log_print(opt, LOG_DEBUG, "Changing link extension %s%s to .%s",
                      adr_nologin(opt, adr_complete), fil_complete, ext);
      else
        hts_log_print(opt, LOG_DEBUG, "Changing link name %s%s to %s",
                      adr_nologin(opt, adr_complete), fil_complete, ext);
    }
    if (ext_chg == 1) {
      // Cut the old extension only when it is empty (a bare trailing dot), the
      // new one, or a recognized one; an unknown trailing ".token" (e.g.
      // /article-1.884291, #115) is part of the name, not an extension.
      const hts_span old_ext = hts_fil_ext(fil);
      const int known_ext = hts_span_empty(old_ext) ||
                            hts_span_eq_ci(old_ext, hts_span_of(ext)) ||
                            is_knowntype(opt, fil) || is_dyntype(old_ext) ||
                            ishtml_ext(old_ext) != -1;
      const char *const dot = hts_path_ext_dot(fil, "/");
      char dot_ext[sizeof(ext) + 1];

      /* the placeholder is temporary, so it keeps the name an undelayed run
         would have picked */
      if (dot != NULL && known_ext && !ext_chg_delayed)
        fil[dot - fil] = '\0'; // cut
      dot_ext[0] = '.';
      strlcpybuff(dot_ext + 1, ext, sizeof(dot_ext) - 1);
      save_append_tail(HTS_BUF(fil), dot_ext);
    } else {
      while((a > fil) && (*a != '/'))
        a--;
      if (*a == '/')
        a++;
      *a = '\0';
      save_append_tail(HTS_BUF(fil), ext);
    }
  }
  // find the last / and the last .
  {
    const char *a = hts_lastcharptr(fil);

    // passer structures
    start_pos = fil;
    while ((a > fil) && (*a != '/')) {
      if (*a == '.')            // point? noter position
        if (!dot_pos)
          dot_pos = a;
      a--;
    }
    if (*a == '/')
      a++;
    nom_pos = a;
  }

  // un nom de fichier est généré
  // s'il existe déja, alors on le mofifie légèrement

  // ajouter nom du site éventuellement en premier
  if (opt->savename_type == -1) {       // utiliser savename_userdef! (%h%p/%n%q.%t)
    const char *a = StringBuff(opt->savename_userdef);
    char BIGSTK tmpltail[HTS_URLMAXSIZE * 2];
    tmpl_out t = {.save = HTS_BUF(afs->save),
                  .tail = HTS_BUF(tmpltail),
                  .clipped = HTS_FALSE};
    char tok;

    tmpltail[0] = '\0';
    /* parse to the end, or the extension the appends protect never arrives */
    while (*a != '\0') {
      if (*a == '%') {
        int short_ver = 0;

        a++;
        if (*a == 's') { // '%s...' selects the short (8.3) form
          short_ver = 1;
          a++;
        }
        if (*a == '\0') /* a '%' or '%s' ending the template */
          break;
        switch (tok = *a++) {
        case '[':              // %[param:prefix_if_not_empty:suffix_if_not_empty:empty_replacement:notfound_replacement]
          if (strchr(a, ']')) {
            int pos = 0;
            char name[5][256];
            char value[256];
            char *c = name[0];
            const char *d;

            for(pos = 0; pos < 5; pos++) {
              name[pos][0] = '\0';
            }
            pos = 0;
            // The + 2 cap is kept so existing names still fit.
            while(*a != '\0' && *a != ']') {
              if (*a == ':') { // next token; past the fifth they are dropped
                c = pos + 1 < 5 ? name[++pos] : NULL;
              } else if (c != NULL &&
                         (size_t) (c - name[pos]) + 2 < sizeof(name[pos])) {
                *c++ = *a;
                *c = '\0';
              }
              a++;
            }
            if (*a == ']') {
              a++;
            }
            if (url_query_value(fil_complete, name[0], HTS_BUF(value))) {
              tmpl_tail(&t, name[1]); /* prefix */
              d = value[0] != '\0'
                      ? unescape_http(catbuff, sizeof(catbuff), value)
                      : NULL;
              if (d && *d) {
                tmpl_add(&t, d); /* value */
              } else {
                tmpl_tail(&t, name[3]); /* empty replacement if any */
              }
              tmpl_tail(&t, name[2]); /* suffix */
            } else {
              tmpl_tail(&t, name[4]); /* not found replacement if any */
            }
          }
          break;
        case '%':
          tmpl_tailc(&t, '%');
          break;
        case 'n': // name without extension
        case 'N': // name with extension
          t.clipped = HTS_FALSE;
          if (dot_pos) {
            if (!short_ver)
              tmpl_addn(&t, nom_pos, (int) (dot_pos - nom_pos));
            else
              tmpl_addn(&t, nom_pos, hts_min_int((int) (dot_pos - nom_pos), 8));
          } else {
            if (!short_ver)
              tmpl_add(&t, nom_pos);
            else
              tmpl_addn(&t, nom_pos, 8);
          }
          if (t.clipped)
            save_keep_clipped_name(HTS_BUF(afs->save), nom_pos);
          if (tok == 'n')
            break;
          tmpl_tailc(&t, '.');
          HTS_FALLTHROUGH;
        case 't': // extension
          if (dot_pos) {
            if (!short_ver)
              tmpl_tail(&t, dot_pos + 1);
            else
              tmpl_tail_short_ext(&t, dot_pos + 1, page_type);
          } else { // the reply's type, html when unknown
            char type_ext[32];

            (void) !hts_mime_browser_ext(HTS_BUF(type_ext), named_type,
                                         hts_span_at(NULL, 0));
            if (!short_ver)
              tmpl_tail(&t, type_ext);
            else
              tmpl_tailn(&t, type_ext, 3);
          }
          break;
        case 'p': // path without trailing /
          if (nom_pos !=
              fil + 1) { // skip when the path is empty (e.g. /index.html)
            if (!short_ver) {
              tmpl_addn(&t, fil, (int) (nom_pos - fil) - 1);
            } else {
              char BIGSTK pth[HTS_URLMAXSIZE * 2], n83[HTS_URLMAXSIZE * 2];

              pth[0] = n83[0] = '\0';
              strncatbuff(pth, fil, (int) (nom_pos - fil) - 1);
              long_to_83(opt->savename_83, HTS_BUF(n83), pth);
              tmpl_add(&t, n83);
            }
          }
          break;
        case 'h':              // host (IDNA decoded if suitable)
          // IDNA / RFC 3492 (Punycode) handling for HTTP(s)
          {
            char *idna;

            /* 8.3 mode does not shorten a host name */
            tmpl_add(&t, save_host(protocol, print_adr, &idna));
            freet(idna);
          }
          break;
        case 'H': // host, raw (old mode)
          if (protocol == PROTOCOL_FILE) {
            if (!short_ver)
              tmpl_add(&t, "localhost");
            else
              tmpl_add(&t, "local");
          } else {
            if (!short_ver)
              tmpl_add(&t, print_adr);
            else
              tmpl_addn(&t, print_adr, 8);
          }
          break;
        case 'M': /* host/address?query MD5 (128-bits) */
        {
          char digest[32 + 2];
          /* sized for both sources, and clipped so a longer one cannot abort */
          char BIGSTK buff[sizeof(afs->af.adr) + sizeof(afs->af.fil)];

          digest[0] = buff[0] = '\0';
          tmpl_cat(HTS_BUF(buff), adr);
          tmpl_cat(HTS_BUF(buff), fil_complete);
          domd5mem(hts_span_of(buff), HTS_BUF(digest), HTS_TRUE);
          tmpl_tail(&t, digest);
        } break;
        case 'Q':
        case 'q': /* query MD5 (128-bits/16-bits)
                      GENERATED ONLY IF query string exists! */
        {
          char md5[32 + 2];

          tmpl_tailn(&t, url_md5(HTS_BUF(md5), hash_fil),
                     (tok == 'Q') ? 32 : 4);
        } break;
        case 'r':
        case 'R':              // protocol
          tmpl_tail(&t, protocol_str[protocol]);
          break;

          /* Patch by Juan Fco Rodriguez to get the full query string */
        case 'k':
          {
            char *d = strchr(fil_complete, '?');

            if (d != NULL) {
              tmpl_add(&t, d);
            }
          }
          break;

        }
      } else
        tmpl_tailc(&t, *a++);
    }
    tmpl_flush(&t);
    /* %n of a dotfile like ".y" is empty: keep a file name (#2249) */
    if (afs->save[0] == '\0' || hts_lastchar(afs->save) == '/') {
      t.clipped = HTS_FALSE;
      tmpl_add(&t, nom_pos);
      if (t.clipped)
        save_keep_clipped_name(HTS_BUF(afs->save), nom_pos);
    }
    //
    // predefined types
    //

  }
  //
  // Structure originale
  else if (opt->savename_type % 100 == 0) {
    if (opt->savename_type != 100) {
      // an odd thousands digit drops the host directory
      if (((opt->savename_type / 1000) % 2) == 0) {
        char *idna;

        add_host_dir(afs, opt, save_host(protocol, print_adr, &idna), max_char);
        if (*fil != '/')
          strcatbuff(afs->save, "/");
        freet(idna);
      }
    }

    hts_lowcase(afs->save);

    /* add name */
    ADD_STANDARD_PATH;
    add_standard_name(afs, dot_pos, nom_pos, hash_fil);

  }
  //
  // Structure html/image
  else {
    // an odd thousands digit drops the top directory
    if (((opt->savename_type / 1000) % 2) == 0) {
      // an odd hundreds digit names it after the host rather than "web"
      if ((opt->savename_type / 100) % 2) {
        char *idna;

        add_host_dir(afs, opt, save_host(protocol, print_adr, &idna), max_char);
        strcatbuff(afs->save, "/");
        freet(idna);
      } else {
        strcatbuff(afs->save, "web/");
      }
    }
    // si un html à coup sûr
    if ((ext_chg != 0) ? (ishtml_ext(hts_span_of(ext)) == 1)
                       : (ishtml(opt, fil) == 1)) {
      if (opt->savename_type % 100 == 2) {      // html/
        strcatbuff(afs->save, "html/");
      }
    } else {
      if ((opt->savename_type % 100 == 1) || (opt->savename_type % 100 == 2)) { // html & images
        strcatbuff(afs->save, "images/");
      }
    }

    switch (opt->savename_type % 100) {
    case 4:
    case 5: { // one directory per file type
      // html?
      if ((ext_chg != 0) ? (ishtml_ext(hts_span_of(ext)) == 1)
                         : (ishtml(opt, fil) == 1)) {
        if (opt->savename_type % 100 == 5)
          strcatbuff(afs->save, "html/");
      } else {
        const char *const a = hts_path_ext_dot(fil, "/");

        if (a == NULL)
          strcatbuff(afs->save, "other");
        else /* an extension off the wire, clipped to leave room for the "/" */
          url_savename_addstr(HTS_BUF_N(afs->save, sizeof(afs->save) - 1),
                              a + 1);
        strcatbuff(afs->save, "/");
      }
      add_standard_name(afs, dot_pos, nom_pos, hash_fil);
    } break;
    case 99:{                  // 'codé' .. c'est un gadget
        size_t i;
        size_t j;
        const char *a;
        char C[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
        int L;

        // pseudo-CRC sur fil et adr pour initialiser générateur aléatoire..
        unsigned int s = 0;

        L = (int) strlen(C);
        for(i = 0; fil_complete[i] != '\0'; i++) {
          s += (unsigned int) fil_complete[i];
        }
        for(i = 0; adr_complete[i] != '\0'; i++) {
          s += (unsigned int) adr_complete[i];
        }
        srand(s);

        j = strlen(afs->save);
        for(i = 0; i < 8; i++) {
          char c = C[(rand() % L)];

          afs->save[i + j] = c;
        }
        afs->save[i + j] = '\0';
        // append the extension
        a = hts_path_ext_dot(fil, "/");
        if (a != NULL) {
          save_append_tail(HTS_BUF(afs->save), a);
        }
    } break;
    default: // the file name alone, without its directories
      add_standard_name(afs, dot_pos, nom_pos, hash_fil);
      break;
    }

    hts_lowcase(afs->save);

    if (hts_lastchar(afs->save) == '/')
      save_append_tail(HTS_BUF(afs->save), DEFAULT_HTML);
  }

  // Without an extension, add the type's (not used for delayed types)
  // so /a/b and /a/b/index.html cannot clash.
  if (opt->savename_type != -1 &&
      opt->savename_delayed != HTS_SAVENAME_DELAYED_HARD) {
    if (hts_path_ext_dot(afs->save, "/") == NULL) {
      char type_ext[32] = ".";

      (void) !hts_mime_browser_ext(
          hts_buf_at(type_ext + 1, sizeof(type_ext) - 1), named_type,
          hts_span_at(NULL, 0));
      save_append_tail(HTS_BUF(afs->save), type_ext);
      hts_log_print(opt, LOG_DEBUG, "Default type extension set for %s%s => %s",
                    adr_nologin(opt, adr_complete), fil_complete, afs->save);
    }
  }
  // éviter les / au début (cause: N100)
  if (afs->save[0] == '/') {
    char BIGSTK tempo[HTS_URLMAXSIZE * 2];

    strcpybuff(tempo, afs->save + 1);
    strcpybuff(afs->save, tempo);
  }

  /* Cleanup reserved or forbidden characters. */
  {
    const hts_boolean keep = clean_urls_keeps_chars(opt);
    size_t i;
    for(i = 0 ; afs->save[i] != '\0' ; i++) {
      unsigned char c = (unsigned char) afs->save[i];
      if (c < 32                 // control
          || c == 127            // unwise
          || (c == '~' && !keep) // unix unwise
          || c == '\\'           // windows separator
          || (c == ':' && !keep) // windows forbidden
          || c == '*'            // windows forbidden
          || c == '?'            // windows forbidden
          || c == '\"'           // windows forbidden
          || c == '<'            // windows forbidden
          || c == '>'            // windows forbidden
          || c == '|'            // windows forbidden
          //|| c == '@' // ?
          || (opt->savename_83 == HTS_SAVENAME_83_ISO9660 // CDROM
              && (c == '-' || c == '=' || c == '+'))) {
        afs->save[i] = '_';
      }
    }
  }

  // éliminer les // (comme ftp://)
  cleanDoubleSlash(afs->save);

  /* Before path_html is prepended, so the user's own output directory keeps
     its name. */
  url_savename_escape_reserved(HTS_BUF(afs->save),
                               url_savename_host_first(opt));

  /* The type is settled, so the cleanup and cut passes below must not create a
     page name. */
  was_page = page_type || save_is_page(afs->save);
  /* Strip ending . or ' ' forbidden on windoz */
  clean_ending(opt, afs->save);
  /* Blanking a dots-only component leaves '//' behind. */
  cleanDoubleSlash(afs->save);

  // conversion 8-3 .. y compris pour les répertoires
  if (opt->savename_83) {
    char BIGSTK n83[HTS_URLMAXSIZE * 2];

    long_to_83(opt->savename_83, HTS_BUF(n83), afs->save);
    strcpybuff(afs->save, n83);
  }
  // enforce stricter ISO9660 compliance (bug reported by Steffo Carlsson)
  // Level 1 File names are restricted to 8 characters with a 3 character extension, 
  // upper case letters, numbers and underscore; maximum depth of directories is 8.
  // This will be our "DOS mode"
  // L2: 31 characters
  // A-Z,0-9,_
  if (opt->savename_83 > 0) {
    const char *const last = hts_path_ext_dot(afs->save, "/\\");
    char *a;

    for(a = afs->save; *a != '\0'; a++) {
      if (*a >= 'a' && *a <= 'z') {
        *a -= 'a' - 'A';
      } else if (*a == '.') {
        if (a != last) {
          *a = '_';
        }
      } else
        if (!
            ((*a >= 'A' && *a <= 'Z') || (*a >= '0' && *a <= '9') || *a == '_'
             || *a == '/' || *a == '\\')) {
        *a = '_';
      }
    }
  }

  /* ensure that there is no ../ (potential vulnerability) */
  fil_simplifie(afs->save);

  /* convert name to UTF-8 ? Note: already done while parsing. */

  /* cleanEndingSpaceOrDot() can restore a leading slash. Strip it so the
     reserved-name and 8.3 passes above see the same name. */
  stripLeadingSlashes(afs->save);
  save_unmake_page(HTS_BUF(afs->save), was_page, opt->savename_83 != 0);

  /* callback */
  {
    /* The hook's name joins the output directory unsanitized, so refuse an
       absolute or ".." name, because an absolute one has no "../" to drop. */
    char BIGSTK engine_save[HTS_URLMAXSIZE * 2];

    strcpybuff(engine_save, afs->save);
    RUN_CALLBACK5(opt, savename, adr_complete, fil_complete, referer_adr,
                  referer_fil, afs->save);
    if (!hts_path_is_relative_contained(afs->save)) {
      hts_log_print(opt, LOG_WARNING,
                    "engine: save-name: the hook returned \"%s\", which leaves "
                    "the mirror, so the engine keeps \"%s\"",
                    afs->save, engine_save);
      strcpybuff(afs->save, engine_save);
    }
  }

  hts_log_print(opt, LOG_DEBUG, "engine: save-name: local name: %s%s -> %s",
                adr_nologin(opt, adr), fil, afs->save);

  /* Ensure that the MANDATORY "temporary" extension is set */
  if (ext_chg_delayed && !IS_DELAYED_EXT(afs->save))
    save_append_tail(HTS_BUF(afs->save), "." DELAYED_EXT);
  /* the hook may name a page, but the cuts below may not */
  was_page = page_type || save_is_page(afs->save);
  // Cap the save path: the final parent+name is copied into a fixed buffer that
  // aborts() on overflow (htssafe.h), so clamp every ceiling to fit it.
#define HTS_SAVE_BUFSIZE (HTS_URLMAXSIZE * 2) /* sizeof(afs->save) */
#define HTS_PATH_TAIL_RESERVE (HTS_SAVE_BUFSIZE - HTS_SAVENAME_CAP)
#ifdef _WIN32
  // MAX_PATH minus 8.3 headroom (MSDN) minus the ".delayed" marker; raising it
  // needs the engine to "\\?\"-prefix its paths, which is separate work.
#define HTS_MAX_PATH_LEN (260 - 12 - 12)
#define MAX_SEG_LEN 48
// Windows counts a name in UTF-16 units, which MAX_SEG_LEN already bounds.
#define HTS_SEG_BYTES_MAX ((size_t) -1)
#else
  // #133: use the platform's own PATH_MAX/NAME_MAX (Linux/Android 4096, macOS
  // 1024) rather than the far smaller Windows MAX_PATH.
#ifdef PATH_MAX
#define HTS_PATH_MAX_ PATH_MAX
#else
#define HTS_PATH_MAX_ 1024
#endif
#ifdef NAME_MAX
#define HTS_NAME_MAX_ NAME_MAX
#else
#define HTS_NAME_MAX_ 255
#endif
#define HTS_MAX_PATH_LEN                                                       \
  ((HTS_PATH_MAX_ - HTS_PATH_TAIL_RESERVE) <                                   \
           (HTS_SAVE_BUFSIZE - HTS_PATH_TAIL_RESERVE)                          \
       ? (HTS_PATH_MAX_ - HTS_PATH_TAIL_RESERVE)                               \
       : (HTS_SAVE_BUFSIZE - HTS_PATH_TAIL_RESERVE))
#define MAX_SEG_LEN (HTS_NAME_MAX_ > 64 ? HTS_NAME_MAX_ - 16 : HTS_NAME_MAX_)
// A segment over NAME_MAX bytes cannot be created, however short the path.
#define HTS_SEG_BYTES_MAX ((size_t) HTS_NAME_MAX_)
#endif
#define MIN_LAST_SEG_RESERVE 12
#define MAX_LAST_SEG_RESERVE 24
  const hts_boolean pathTooLong =
      hts_stringLengthUTF8(afs->save) +
          hts_stringLengthUTF8(StringBuff(opt->path_html_utf8)) >=
      HTS_MAX_PATH_LEN;
  if (pathTooLong || has_long_segment(afs->save, HTS_SEG_BYTES_MAX)) {
    // Cut by character but keep the original bytes, so the name cannot grow.
    size_t nChars;
    size_t *charByte = utf8_char_offsets(afs->save, &nChars);
    if (charByte != NULL) {
      const size_t parentLen =
        hts_stringLengthUTF8(StringBuff(opt->path_html_utf8));
      // parent path length is not insane (otherwise, ignore and pick 200 as
      // suffix length)
      const size_t maxLen =
        parentLen <
        HTS_MAX_PATH_LEN - HTS_MAX_PATH_LEN / 4
        ? HTS_MAX_PATH_LEN - parentLen : HTS_MAX_PATH_LEN;
      size_t i, j, lastSeg, lastSegSize, dirSize, dirBytes;
      // an unwritable segment is also cut to MAX_SEG_LEN bytes
      hts_boolean longSeg = seg_too_long(afs->save, HTS_SEG_BYTES_MAX);
      size_t outByte = 0;
      // byte where the kept tail starts, read before the cut moves bytes
      const size_t markByte = save_tail_offset(afs->save);

      // pick up last segment
      for (i = 0, lastSeg = 0; i < nChars; i++) {
        if (afs->save[charByte[i]] == '/') {
          lastSeg = i + 1;
        }
      }
      lastSegSize = nChars - lastSeg;
      if (lastSegSize > MAX_LAST_SEG_RESERVE) {
        lastSegSize = MAX_LAST_SEG_RESERVE;
      }
      else if (lastSegSize < MIN_LAST_SEG_RESERVE) {
        lastSegSize = MIN_LAST_SEG_RESERVE;
      }

      // keep what fits of each directory, in characters and in bytes
      for (i = 0, j = 0, dirSize = 0, dirBytes = 0;
           i + 1 < lastSeg && j + lastSegSize < maxLen; i++) {
        const size_t charLen = charByte[i + 1] - charByte[i];

        // reset segment counting
        if (afs->save[charByte[i]] == '/') {
          dirSize = 0;
          dirBytes = 0;
          longSeg =
              seg_too_long(afs->save + charByte[i] + 1, HTS_SEG_BYTES_MAX);
        }

        // copy if not too long
        if (dirSize < MAX_SEG_LEN &&
            (!longSeg || charLen <= MAX_SEG_LEN - dirBytes)) {
          utf8_keep_char(afs->save, charByte, i, &outByte);
          j++;
          dirSize++;
          dirBytes += charLen;
        } else {
          dirSize = MAX_SEG_LEN; // keep a prefix: skip the rest of the segment
        }
      }

      // last segment, after its separator if the name has a directory part
      if (lastSeg > 0) {
        utf8_keep_char(afs->save, charByte, lastSeg - 1, &outByte);
        j++;
      }
#define MAX_UTF8_SEQ_CHARS 4
      {
        // #623: the ".delayed" placeholder marker sits at the tail; cutting
        // through it drops IS_DELAYED_EXT, so the file is never renamed to its
        // final name. Reserve the trailing ".<id>.delayed" across the cut.
        size_t markStart;
        // #852: clamp the name like any directory segment; it was bounded by
        // the whole path alone, so one component could run to maxLen.
        size_t tailLen, headLen, tailBytes, headBytes = (size_t) -1;

        // the same tail start as a character index
        for (markStart = nChars;
             markStart > 0 && charByte[markStart - 1] >= markByte; markStart--)
          ;
        tailLen = nChars - markStart;
        headLen = tailLen < MAX_SEG_LEN ? MAX_SEG_LEN - tailLen : 0;
        tailBytes = charByte[nChars] - charByte[markStart];
        if (seg_too_long(afs->save + charByte[lastSeg], HTS_SEG_BYTES_MAX))
          headBytes = tailBytes < MAX_SEG_LEN ? MAX_SEG_LEN - tailBytes : 0;

        // head, bounded so the reserved tail still fits, then the tail itself
        for (i = lastSeg; i < markStart && i - lastSeg < headLen &&
                          charByte[i + 1] - charByte[lastSeg] <= headBytes &&
                          j < maxLen && tailLen < maxLen - j;
             i++, j++)
          utf8_keep_char(afs->save, charByte, i, &outByte);
        for (i = markStart; i < nChars && j < maxLen; i++, j++)
          utf8_keep_char(afs->save, charByte, i, &outByte);
      }
      afs->save[outByte] = '\0';
      freet(charByte);

      // log in debug
      hts_log_print(opt, LOG_DEBUG, "Too long filename shortened: %s%s => %s",
                    adr_nologin(opt, adr_complete), fil_complete, afs->save);
    } else {
      hts_log_print(opt, LOG_ERROR, "Out of memory shortening: %s", afs->save);
    }

    // Re-check again ending space or dot after cut (see bug #5)
    cleanEndingSpaceOrDot(afs->save);
  }
  // Parent+name must fit a fixed byte buffer, so hard-cut on a codepoint
  // boundary (#133).
  {
    const size_t parentBytes = strlen(StringBuff(opt->path_html_utf8));
    const size_t cap = HTS_SAVENAME_CAP;
    // Shrink only the name, because an empty name would collide across URLs.
    if (parentBytes < cap) {
      const size_t budget = cap - parentBytes;
      if (strlen(afs->save) > budget) {
        const size_t off = save_tail_offset(afs->save);

        /* cut the name, keep its tail */
        if (strlen(afs->save + off) < budget) {
          char BIGSTK tail[HTS_URLMAXSIZE * 2];

          strcpybuff(tail, afs->save + off);
          afs->save[off] = '\0';
          save_append_tail(hts_buf_at(afs->save, budget + 1), tail);
        } else {
          afs->save[utf8_cut(afs->save, budget)] = '\0';
        }
        clean_ending(opt, afs->save);
      }
    }
  }
  /* The cleanup, 8.3 and cut passes above can blank a directory or rebuild
     a reserved name, so check the final name again. */
  cleanDoubleSlash(afs->save);
  stripLeadingSlashes(afs->save);
  /* after every cut, which can end a component on "~hts-tmp" */
  escape_kept_chars(opt, afs->save);
  {
    /* bounded so an added '_' keeps parent+name under the cap */
    const size_t parentBytes = strlen(StringBuff(opt->path_html_utf8));
    const hts_buf capped =
        parentBytes < HTS_SAVENAME_CAP
            ? hts_buf_at(afs->save, HTS_SAVENAME_CAP - parentBytes + 1)
            : HTS_BUF(afs->save);

    url_savename_escape_reserved(capped, url_savename_host_first(opt));
    save_unmake_page(capped, was_page, opt->savename_83 != 0);
  }
#undef MAX_UTF8_SEQ_CHARS
#undef MIN_LAST_SEG_RESERVE
#undef MAX_LAST_SEG_RESERVE
#undef MAX_SEG_LEN
#undef HTS_SEG_BYTES_MAX
#undef HTS_MAX_PATH_LEN
#undef HTS_PATH_TAIL_RESERVE
#undef HTS_SAVE_BUFSIZE
#ifndef _WIN32
#undef HTS_PATH_MAX_
#undef HTS_NAME_MAX_
#endif

  // chemin primaire éventuel A METTRE AVANT
  if (strnotempty(StringBuff(opt->path_html_utf8))) {
    char BIGSTK tempo[HTS_URLMAXSIZE * 2];

    strcpybuff(tempo, StringBuff(opt->path_html_utf8));
    strcatbuff(tempo, afs->save);
    strcpybuff(afs->save, tempo);
  }
  // Before the collision search, so a name already taken this run still moves.
  // a refused type keeps its .delayed placeholder
  if (ext_chg_delayed && !mime_refused && !type_unconfirmed)
    url_savename_undelay(opt, HTS_BUF(afs->save), ext);

  // rename on collision: the ADR_PATH lookup at the top of url_savename()
  // returned any link this URL already is, so the name's holder is another URL
  if (!url_only && opt->liens != NULL)
    savename_escape_file_dirs(HTS_BUF(afs->save), hash,
                              strlen(StringBuff(opt->path_html_utf8)));
  if (!url_only && opt->liens != NULL &&
      (hash_savename_held_by_miss(hash, afs->save) ||
       savename_is_dir(hash, afs->save) ||
       !savename_free_for_chain(
           opt, hash_read(hash, afs->save, NULL, HASH_STRUCT_FILENAME),
           former))) {
    /* the naming mode, which decides each name the walk tries */
    const char kind = (char) ('0' + opt->savename_83);
    hts_boolean regular;

    /* record each run between irregular steps, or one such step would make
       every later walk probe all the names again */
    do {
      char BIGSTK node[HTS_URLMAXSIZE * 2];
      int last = 0, steps, s;

      strcpybuff(node, afs->save);
      steps = savename_walk(HTS_BUF(afs->save), opt, hash, max_char, kind,
                            &last, &regular);
      /* every name this run passed leads to LAST: let later walks jump */
      for (s = 0; s < steps; s++) {
        const int skip = hash_savename_next(hash, kind, node);
        hts_boolean step_regular = HTS_TRUE; /* already known regular */

        hash_savename_next_set(hash, kind, node, last);
        (void) savename_collision_next(HTS_BUF(node), opt, max_char, skip,
                                       &step_regular);
      }
    } while (!regular);
  }
  /* an error page keeps today's name on purpose, so it draws no warning */
  if (opt->clean_urls && !url_only &&
      (resolved_status == 0 || HTTP_IS_OK(resolved_status)))
    clean_urls_check_page(opt, adr_complete, fil_complete, url_path, afs->save);

  return 0;
}

/* See htsname.h. A loop rather than recursion, so pauses never grow the stack.
 */
int url_savename(lien_adrfilsave *const afs, lien_adrfil *const former,
                 const char *referer_adr, const char *referer_fil,
                 httrackp *opt, struct_back *sback, cache_back *cache,
                 hash_struct *hash, int ptr, int numero_passe,
                 const lien_back *headers) {
  lien_adrfil kept;
  int r;

  if (former != NULL)
    kept = *former;
  while ((r = url_savename_try(afs, former, referer_adr, referer_fil, opt,
                               sback, cache, hash, ptr, numero_passe, headers,
                               HTS_FALSE)) == URL_SAVENAME_REPROBE) {
    if (former != NULL) /* the redirect seen before the pause may not recur */
      *former = kept;
  }
  return r;
}

/* The name afs's URL holds in the link table, or else the one it would get as
   a 200 HTML page, ignoring collisions. HTS_FALSE when no name results. */
static HTS_CHECK_RESULT hts_boolean url_savename_page(
    lien_adrfilsave *const afs, httrackp *opt, hash_struct *hash) {
  lien_back *page = calloct(1, sizeof(*page));
  int r;

  if (page == NULL)
    return HTS_FALSE;
  page->status = STATUS_FREE;
  page->r.statuscode = HTTP_OK;
  strcpybuff(page->r.contenttype, "text/html");
  r = url_savename_try(afs, /*former=*/NULL, /*referer_adr=*/"",
                       /*referer_fil=*/"", opt, /*sback=*/NULL, /*cache=*/NULL,
                       hash, /*ptr=*/-1, /*numero_passe=*/0, page,
                       /*url_only=*/HTS_TRUE);
  freet(page);
  return r == 0;
}

/* Build the md5-based name into b. */
void standard_name(hts_buf b, const char *dot_pos, const char *nom_pos,
                   const char *fil, int short_ver) {
  char md5[32 + 2];
  htsbuff bb;
  size_t room, md5_len, ext_len, ext_tail, name_len;

  assertf(b.size != 0);
  bb = htsbuff_ptr(b.p, b.size);
  room = b.size - 1;
  md5_len = strnlen(url_md5(HTS_BUF(md5), fil), 4);
  ext_len = dot_pos == NULL
                ? 0
                : (short_ver ? strnlen(dot_pos + 1, 3) : strlen(dot_pos + 1));
  /* the "." plus the extension, or 0 once the extension is dropped */
  ext_tail = dot_pos != NULL ? 1 + ext_len : 0;
  if (dot_pos != NULL)
    name_len = short_ver ? (size_t) hts_min_i64(dot_pos - nom_pos, 8)
                         : (size_t) (dot_pos - nom_pos);
  else
    name_len = short_ver ? strnlen(nom_pos, 8) : strlen(nom_pos);
  /* too long: drop the extension, then the md5, but keep one name byte */
  if (md5_len + ext_tail > room || name_len > room - (md5_len + ext_tail)) {
    const size_t min_name = name_len > 0 ? 1 : 0;

    if (ext_tail > room - hts_min_size(room, min_name + md5_len))
      ext_tail = 0;
    if (md5_len + ext_tail > room - hts_min_size(room, min_name))
      md5_len = 0;
    name_len =
        hts_min_size(name_len, room - hts_min_size(room, md5_len + ext_tail));
  }
  if (name_len + md5_len + ext_tail == 0 && dot_pos != NULL) {
    /* a bare ".ext" name: keep its bytes, never a new dotfile */
    htsbuff_catn(&bb, dot_pos + 1, room);
    return;
  }
  htsbuff_catn(&bb, nom_pos, name_len);
  /* MD5 - 16 bits */
  htsbuff_catn(&bb, md5, md5_len);
  if (ext_tail != 0) {
    htsbuff_catc(&bb, '.');
    htsbuff_catn(&bb, dot_pos + 1, ext_len);
  }
}

char *url_md5(hts_buf digest, const char *fil) {
  const char *const query = strchr(fil, '?');
  char hex[33];

  assertf(digest.size != 0);
  digest.p[0] = '\0';
  if (query != NULL) {
    domd5mem(hts_span_of(query + 1), HTS_BUF(hex), HTS_TRUE);
    hts_buf_cpy_clip(digest, hex);
  }
  return digest.p;
}

void url_savename_addstr(hts_buf d, const char *s) {
  size_t i = strlen(d.p);

  if (i + 1 >= d.size) /* nothing fits, and d already carries its NUL */
    return;
  while (*s != '\0' && i + 1 < d.size)
    d.p[i++] = *s++;
  d.p[i] = '\0';
}

hts_boolean url_savename_refname(const char *adr, const char *fil,
                                 hts_buf filename) {
  unsigned char bindigest[16];
  char hex[33];
  struct MD5Context ctx;

  hts_md5_init(&ctx);
  MD5Update(&ctx, (const unsigned char *) adr, (int) strlen(adr));
  MD5Update(&ctx, (const unsigned char *) ",", 1);
  MD5Update(&ctx, (const unsigned char *) fil, (int) strlen(fil));
  MD5Final(bindigest, &ctx);
  if (hts_hex_encode(hts_span_at((const char *) bindigest, 16), HTS_BUF(hex)) &&
      hts_buf_printf(filename, CACHE_REFNAME "/%s.ref", hex))
    return HTS_TRUE;
  filename.p[0] = '\0';
  return HTS_FALSE;
}

/* note: return a local filename */
char *url_savename_refname_fullpath(httrackp * opt, const char *adr,
                                    const char *fil) {
  char digest_filename[64];
  HTS_STATIC_ASSERT(sizeof(CACHE_REFNAME "/") + 32 + sizeof(".ref") - 1 <=
                        sizeof(digest_filename),
                    refname_fits);

  // The assert above guarantees the name fits.
  (void) !url_savename_refname(adr, fil, HTS_BUF(digest_filename));
  return hts_logpath(opt, digest_filename);
}

hts_boolean url_savename_refname_remove(httrackp *opt, const char *adr,
                                        const char *fil) {
  char *filename = url_savename_refname_fullpath(opt, adr, fil);

  // an absent ref counts as removed
  if (UNLINK(filename) != 0 && errno != ENOENT)
    return HTS_FALSE;
  if (opt->refs_written != NULL)
    (void) coucal_remove((coucal) opt->refs_written, filename);
  return HTS_TRUE;
}

void url_savename_refname_written(httrackp *opt, const char *filename) {
  if (opt->refs_written != NULL)
    coucal_add((coucal) opt->refs_written, filename, 1);
}

hts_boolean url_savename_refname_may_exist(httrackp *opt,
                                           const char *filename) {
  return opt->refs_written == NULL ||
         coucal_exists((coucal) opt->refs_written, filename);
}

void url_savename_refnames_start(httrackp *opt) {
  url_savename_refnames_free(opt);
  /* Only a certain absence counts: any other failure probes every ref. */
  if (hts_path_absent(hts_logpath(opt, CACHE_REFNAME)))
    opt->refs_written = coucal_new(0);
}

void url_savename_refnames_free(httrackp *opt) {
  if (opt->refs_written != NULL) {
    coucal table = (coucal) opt->refs_written;

    coucal_delete(&table);
    opt->refs_written = NULL;
  }
}

/* Contract in htsname.h. */
hts_boolean hts_redirect_same_file(httrackp *opt, hash_struct *hash,
                                   const char *cur_adr, const char *cur_fil,
                                   const char *cur_sav, const char *moved_adr,
                                   const char *moved_fil) {
  lien_adrfilsave BIGSTK cur, moved;

  if (!opt->clean_urls) {
    const int norm_slash = opt->urlhack && !opt->no_slash_dedup;
    const int norm_query = opt->urlhack && !opt->no_query_dedup;

    if (hts_strcasecmp(jump_identification_const(moved_adr),
                       jump_identification_const(cur_adr)) != 0)
      return HTS_FALSE;
    fil_normalized_filtered_ex(moved_fil, moved.af.fil, NULL, norm_slash,
                               norm_query);
    fil_normalized_filtered_ex(cur_fil, cur.af.fil, NULL, norm_slash,
                               norm_query);
    return hts_strcasecmp(moved.af.fil, cur.af.fil) == 0;
  }
  memset(&cur, 0, sizeof(cur));
  memset(&moved, 0, sizeof(moved));
  strcpybuff(cur.af.adr, cur_adr);
  strcpybuff(cur.af.fil, cur_fil);
  strcpybuff(moved.af.adr, moved_adr);
  strcpybuff(moved.af.fil, moved_fil);
  /* a placeholder is no name yet */
  if (strnotempty(cur_sav) && !IS_DELAYED_EXT(cur_sav))
    strcpybuff(cur.save, cur_sav);
  else if (!url_savename_page(&cur, opt, hash))
    return HTS_FALSE;
  if (!url_savename_page(&moved, opt, hash))
    return HTS_FALSE;
  return strcmp(cur.save, moved.save) == 0;
}
