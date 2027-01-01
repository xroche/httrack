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
/* File: htsbundle.c subroutines:                               */
/*       login bundles named by a start URL                     */
/* ------------------------------------------------------------ */

#include "htsbundle.h"

#include "htscore.h"
#include "htscmdline.h"
#include "htslib.h"
#include "htslines.h"
#include "htspsl.h"
#include "htsio.h"
#include "htscharset.h"
#include "htsencoding.h"
#include "htssafe.h"
#include "htsarrays.h"
#include "htscookiefile.h"

#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The size of a scope entry: a domain, or "=" and a host alone. */
#define SCOPE_ENTRY_SIZE (COOKIE_MAX_DOMAIN + 1)

/* A bundle line, the jar aside, holds fewer bytes than this. */
#define BUNDLE_LINE_MAX 8192

/* A bundle holds at most this many url lines, and as many scope entries. */
#define BUNDLE_LIST_MAX 256

/* A bundle's header lines, with their CRLFs, fit in this many bytes, so the
   request still has room for the rest. */
#define BUNDLE_HEADERS_MAX 8192

/* Owned heap strings. */
typedef TypedArray(char *) strlist;

typedef struct bundle {
  char name[HTS_BUNDLE_NAME_MAX];
  char file[HTS_URLMAXSIZE * 2];
  strlist start_urls; /* the start URLs naming it */
  strlist urls;       /* its url lines */
  /* lowercase domains, each covering its subdomains, or "=host" for a host
     alone */
  strlist scope;
  strlist home; /* the entries its start URLs and url lines alone give */
  char *ua; /* NULL when it gives none */
  char *login; /* its login line, NULL when it gives none */
  String headers;
  hts_boolean https_only;  /* Are its headers for https alone? */
  hts_boolean scope_given; /* Do scope lines replace the default scope? */
} bundle;

typedef struct hts_bundle_state {
  TypedArray(bundle) items;
  t_cookie *named; /* keys of the jar records the bundles name, or NULL */
} hts_bundle_state;

static hts_boolean strlist_add(strlist *list, const char *s) {
  char *copy = strdupt(s);

  if (copy != NULL && TypedArrayPush(*list, copy))
    return HTS_TRUE;
  freet(copy);
  return HTS_FALSE;
}

static void strlist_free(strlist *list) {
  size_t i;

  for (i = 0; i < TypedArraySize(*list); i++)
    freet(TypedArrayNth(*list, i));
  TypedArrayFree(*list);
}

/* Forget what reading b's file gave. */
static void bundle_clear(bundle *b) {
  strlist_free(&b->urls);
  strlist_free(&b->scope);
  strlist_free(&b->home);
  freet(b->ua);
  freet(b->login);
  StringClear(b->headers);
  b->https_only = HTS_FALSE;
  b->scope_given = HTS_FALSE;
}

/* Is name a Windows device name, such as CON, aux.txt or com1? */
static hts_boolean bundle_name_is_device(const char *name) {
  static const char *const devices[] = {"con", "prn", "aux", "nul"};
  const size_t base = strcspn(name, ".");
  char dev[5];
  size_t i;

  if (base < 3 || base > 4 ||
      !hts_buf_put_span(HTS_BUF(dev), hts_span_at(name, base)))
    return HTS_FALSE;
  hts_lowcase(dev);
  if (base == 4)
    return (strncmp(dev, "com", 3) == 0 || strncmp(dev, "lpt", 3) == 0) &&
           dev[3] >= '1' && dev[3] <= '9';
  for (i = 0; i < sizeof(devices) / sizeof(devices[0]); i++) {
    if (strcmp(dev, devices[i]) == 0)
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Contract in htsbundle.h. */
const char *hts_bundle_name_unescaped(const char *name) {
  return name[0] == '_' && bundle_name_is_device(name + 1) ? name + 1 : name;
}

/* Why name is not a bundle name, or NULL when it is one. */
static const char *bundle_name_refusal(const char *name) {
  const size_t len = strlen(name);

  if (len >= HTS_BUNDLE_NAME_MAX)
    return "invalid login bundle name: 128 bytes or more";
  if (len == 0 ||
      strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
                   "0123456789._-") != len)
    return "invalid login bundle name: use letters, digits, '.', '_' and '-'";
  if (name[0] == '.' || strstr(name, "..") != NULL)
    return "invalid login bundle name: it starts with '.' or holds \"..\"";
  if (bundle_name_is_device(name))
    return "invalid login bundle name: a Windows device name";
  return NULL;
}

/* Write dir/name.hts into dst. HTS_FALSE when it does not fit. */
static hts_boolean bundle_path(hts_buf dst, const char *dir, const char *name) {
  const size_t dlen = strlen(dir);

  return hts_buf_printf(
      dst, "%s%s%s.hts", dir,
      dlen != 0 && dir[dlen - 1] != '/' && dir[dlen - 1] != '\\' ? "/" : "",
      name);
}

hts_boolean hts_word_names_bundle(const char *w) {
  return w[0] != '+' && w[0] != '-' && strstrcase(w, HTS_BUNDLE_SUFFIX) != NULL;
}

const char *hts_bundle_refusal(const char *url) {
  const char *const at = strstrcase(url, HTS_BUNDLE_SUFFIX);

  return at != NULL ? bundle_name_refusal(at + strlen(HTS_BUNDLE_SUFFIX))
                    : NULL;
}

/* Cut the suffix off url into name ("" if none). Returns NULL, or why the name
 * is refused. */
static const char *bundle_cut(char *url, hts_buf name) {
  const char *const found = strstrcase(url, HTS_BUNDLE_SUFFIX);
  char *const at = found != NULL ? url + (found - url) : NULL;
  const char *const why = hts_bundle_refusal(url);

  name.p[0] = '\0';
  if (at == NULL || why != NULL)
    return why;
  hts_buf_cpy(name, at + strlen(HTS_BUNDLE_SUFFIX));
  *at = '\0';
  return NULL;
}

static void bundle_state_free(hts_bundle_state *st) {
  size_t i;

  if (st == NULL)
    return;
  for (i = 0; i < TypedArraySize(st->items); i++) {
    bundle *const b = &TypedArrayNth(st->items, i);

    bundle_clear(b);
    strlist_free(&b->start_urls);
    StringFree(b->headers);
  }
  TypedArrayFree(st->items);
  freet(st->named);
  freet(st);
}

void hts_bundle_free(httrackp *opt) {
  bundle_state_free((hts_bundle_state *) opt->bundle_state);
  opt->bundle_state = NULL;
}

/* Record that the start URL url names bundle name. HTS_FALSE when out of
   memory. */
static hts_boolean bundle_add(httrackp *opt, const char *name,
                              const char *url) {
  hts_bundle_state *st = (hts_bundle_state *) opt->bundle_state;
  bundle *b = NULL;
  size_t i;

  if (st == NULL) {
    st = calloct(1, sizeof(*st));
    if (st == NULL)
      return HTS_FALSE;
    opt->bundle_state = st;
  }
  for (i = 0; i < TypedArraySize(st->items) && b == NULL; i++) {
    if (strcmp(TypedArrayNth(st->items, i).name, name) == 0)
      b = &TypedArrayNth(st->items, i);
  }
  if (b == NULL) {
    if (!TypedArrayReserve(st->items, 1))
      return HTS_FALSE;
    b = &TypedArrayTail(st->items);
    TypedArraySize(st->items)++;
    memset(b, 0, sizeof(*b));
    StringInit(b->headers);
    strcpybuff(b->name, name);
  }
  return strlist_add(&b->start_urls, url);
}

const char *hts_bundle_take(httrackp *opt, char *url) {
  char name[HTS_BUNDLE_NAME_MAX];
  char BIGSTK typed[HTS_URLMAXSIZE * 3];
  const char *const why = bundle_cut(url, HTS_BUF(name));

  if (why != NULL || name[0] == '\0')
    return why;
  // the scope reads the host the crawl will reach
  if (!hts_escape_typed_login(url, HTS_BUF(typed)))
    return "invalid url";
  return bundle_add(opt, name, typed) ? NULL : "out of memory";
}

/* Read a line of fewer than BUNDLE_LINE_MAX bytes, its line end aside, into
   line. NULL, or why the line is refused: too long, or with a control byte
   other than TAB, because a CR would end a header early. */
static const char *bundle_readline(text_src *src,
                                   char line[BUNDLE_LINE_MAX + 1]) {
  size_t len;

  text_src_readline(src, hts_buf_at(line, BUNDLE_LINE_MAX + 1), &len);
  if (len >= BUNDLE_LINE_MAX)
    return "too long";
  return hts_span_has_control(hts_span_at(line, len), "\t")
             ? "holds a control byte"
             : NULL;
}

/* The major version a "# HTTrack bundle N[.M]" line gives, or -1 when line is
   not one. */
static int bundle_version_of(const char *line) {
  static const char magic[] = "# HTTrack bundle ";
  const char *p = line;
  size_t digits;
  int major;

  if (strncmp(p, magic, sizeof(magic) - 1) != 0)
    return -1;
  p += sizeof(magic) - 1;
  digits = strspn(p, "0123456789");
  if (digits == 0 || digits > 3 || (p[0] == '0' && digits > 1))
    return -1;
  major = atoi(p);
  p += digits;
  if (*p == '.') {
    digits = strspn(++p, "0123456789");
    if (digits == 0)
      return -1;
    p += digits;
  }
  return *p == '\0' ? major : -1;
}

/* Does the scope entry cover host? */
static hts_boolean scope_covers(const char *entry, const char *host) {
  return entry[0] == '=' ? strcmp(entry + 1, host) == 0
                         : cookie_domain_same_site(entry, host);
}

/* The host a scope entry names, without the "=" of a host alone. */
#define SCOPE_ENTRY_HOST(entry) ((entry) + ((entry)[0] == '='))

/* Does one of the first n entries of list cover host? */
static hts_boolean scope_list_covers_n(const strlist *list, size_t n,
                                       const char *host) {
  size_t i;

  for (i = 0; i < n; i++) {
    if (scope_covers(TypedArrayNth(*list, i), host))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Does an entry of list cover host? */
static hts_boolean scope_list_covers(const strlist *list, const char *host) {
  return scope_list_covers_n(list, TypedArraySize(*list), host);
}

static hts_boolean bundle_in_scope(const bundle *b, const char *host) {
  return scope_list_covers(&b->scope, host);
}

/* Does one of the first n entries of b's scope cover a cookie set for domain?
   host gets the folded domain. */
static hts_boolean bundle_keeps_domain(const bundle *b, size_t n,
                                       const char *domain,
                                       char host[COOKIE_MAX_DOMAIN]) {
  return cookie_host(domain, host, COOKIE_MAX_DOMAIN) &&
         scope_list_covers_n(&b->scope, n, host[0] == '.' ? host + 1 : host);
}

/* Add entry to list, up to max. NULL, or why it could not. */
static const char *scope_list_add(strlist *list, const char *entry,
                                  size_t max) {
  size_t i;

  for (i = 0; i < TypedArraySize(*list); i++) {
    if (strcmp(TypedArrayNth(*list, i), entry) == 0)
      return NULL;
  }
  if (TypedArraySize(*list) >= max)
    return "more than 256 scope domains";
  return strlist_add(list, entry) ? NULL : "out of memory";
}

static const char *bundle_scope_add(bundle *b, const char *entry) {
  return scope_list_add(&b->scope, entry, BUNDLE_LIST_MAX);
}

/* Add url's https flag, home entry and default scope to b. NULL, or why it
   could not. */
static const char *bundle_note_url(bundle *b, const char *url) {
  char host[COOKIE_MAX_DOMAIN];
  char entry[SCOPE_ENTRY_SIZE];
  const char *reg;
  const char *why;

  // read the scheme and host where the crawl does, past the leading blanks
  url = hts_typed_url_start(url);
  if (hts_starts_with_ci(url, "https:"))
    b->https_only = HTS_TRUE;
  if (!cookie_url_host(url, HTS_BUF(host)))
    return b->scope_given ? NULL : "cannot work out the bundle's scope";
  // a host with no registrable domain covers itself alone
  reg = hts_host_is_address(hts_span_of(host))
            ? NULL
            : hts_psl_registrable_domain(host);
  snprintf(entry, sizeof(entry), "%s%s", reg != NULL ? "" : "=",
           reg != NULL ? reg : host);
  // no cap: the start URLs and the 256 url lines bound it
  why = scope_list_add(&b->home, entry, SIZE_MAX);
  if (why != NULL || b->scope_given)
    return why;
  return bundle_scope_add(b, entry);
}

/* Clip the reason into err. Returns HTS_FALSE, for the caller to return. */
static HTS_PRINTF_FUN(2, 3) hts_boolean
    bundle_fail(hts_buf err, HTS_FORMAT_STRING const char *fmt, ...) {
  va_list args;

  va_start(args, fmt);
  (void) vslprintfbuff(err.p, err.size, fmt, args);
  va_end(args);
  return HTS_FALSE;
}

/* Copy into entry the scope entry of a scope line naming value. NULL, or why
   the line is refused. */
static const char *bundle_scope_entry(const char *value,
                                      char entry[SCOPE_ENTRY_SIZE]) {
  char dom[COOKIE_MAX_DOMAIN];

  if (value[0] == '.')
    value++;
  if (value[0] == '\0' ||
      strspn(value, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
                    "0123456789.-") != strlen(value) ||
      !hts_buf_try_cpy(HTS_BUF(dom), value))
    return "invalid scope";
  hts_lowcase(dom);
  if (hts_host_is_address(hts_span_of(dom)))
    snprintf(entry, SCOPE_ENTRY_SIZE, "=%s", dom);
  else if (hts_psl_registrable_domain(dom) != NULL)
    strlcpybuff(entry, dom, SCOPE_ENTRY_SIZE);
  else
    return "the scope is a public suffix";
  return NULL;
}

/* Add a scope line's domain to b's scope. */
static hts_boolean bundle_scope_line(bundle *b, const char *value, int lineno,
                                     hts_buf err) {
  char entry[SCOPE_ENTRY_SIZE];
  const char *why = bundle_scope_entry(value, entry);

  if (why == NULL)
    why = bundle_scope_add(b, entry);
  if (why != NULL)
    return bundle_fail(err, "%s, line %d: %s", b->file, lineno, why);
  return HTS_TRUE;
}

/* Copy into dst the scheme, authority and path of the login page url, with
   "/" for no path. Returns NULL, or why url cannot be a login line. */
static const char *bundle_login_url(const char *url, hts_buf dst) {
  char host[COOKIE_MAX_DOMAIN];
  hts_url_view v;
  const hts_boolean ok = hts_url_view_parse(hts_span_of(url), &v);

  if (!hts_starts_with_ci(url, "http://") &&
      !hts_starts_with_ci(url, "https://"))
    return "the login page is not an http or https URL";
  if (hts_span_has_control(hts_span_of(url), "\t"))
    return "the login page holds a control byte";
  if (strchr(url, '\\') != NULL)
    return "the login page holds a backslash";
  if (hts_span_present(v.userinfo))
    return "the login page holds a user name or password";
  if (hts_span_present(v.port) &&
      (!ok || hts_span_empty(v.port) || v.port.len > 5))
    return "the login page has an invalid port";
  if (!ok || !cookie_url_host(url, HTS_BUF(host)))
    return "the login page has no valid host";
  // the query can hold a secret
  if (!hts_buf_put_span(dst, hts_span_between(url, v.path.p + v.path.len)) ||
      (hts_span_empty(v.path) && !hts_buf_try_cat(dst, "/")))
    return "the login page is too long";
  return NULL;
}

/* Read b's lines up to "cookies", leaving fp at its jar. *cookies_line gets
   the number of that line, or 0 when b has no cookies. */
static hts_boolean bundle_parse(httrackp *opt, bundle *b, text_src *src,
                                int *cookies_line, hts_buf err) {
  static const char bom[] = "\xEF\xBB\xBF";
  static const char *const keys[] = {
      HTS_SPAN_WORDS("url", "ua", "header", "scope", "login")};
  char BIGSTK line[BUNDLE_LINE_MAX + 1];
  int lineno = 1;
  int version;
  const char *why = bundle_readline(src, line);

  if (why != NULL)
    return bundle_fail(err, "%s, line 1: %s", b->file, why);
  version = bundle_version_of(
      strncmp(line, bom, sizeof(bom) - 1) == 0 ? line + sizeof(bom) - 1 : line);
  if (version < 0)
    return bundle_fail(err,
                       "%s: not an HTTrack bundle, the first line must be "
                       "\"# HTTrack bundle 1\"",
                       b->file);
  if (version != 1)
    return bundle_fail(err, "%s: bundle version %d is not supported", b->file,
                       version);
  *cookies_line = 0;
  while (!src->eof) {
    const char *value;
    hts_span key;

    lineno++;
    why = bundle_readline(src, line);
    if (why != NULL)
      return bundle_fail(err, "%s, line %d: %s", b->file, lineno, why);
    if (line[0] == '\0' || line[0] == '#')
      continue;
    key = hts_span_at(line, strcspn(line, " \t"));
    value = line + key.len;
    value += strspn(value, " \t");
    if (hts_span_eq(key, hts_span_of("cookies"))) {
      if (*value != '\0')
        return bundle_fail(err, "%s, line %d: \"cookies\" takes no value",
                           b->file, lineno);
      *cookies_line = lineno;
      return HTS_TRUE;
    }
    if (hts_span_index(key, keys) < 0) {
      /* a key in lowercase letters is no secret, so it alone is named */
      const hts_boolean shown =
          key.len <= 32 &&
          strspn(line, "abcdefghijklmnopqrstuvwxyz") == key.len;

      hts_log_print(opt, LOG_WARNING, "Bundle %s, line %d: unknown key%s%.*s",
                    b->file, lineno, shown ? " " : "",
                    shown ? (int) key.len : 0, line);
      continue;
    }
    if (*value == '\0')
      return bundle_fail(err, "%s, line %d: no value", b->file, lineno);
    if (hts_span_eq(key, hts_span_of("url"))) {
      char host[COOKIE_MAX_DOMAIN];
      char BIGSTK typed[HTS_URLMAXSIZE * 3];

      // a typed login reads up to the last '@' before the first '/'
      if (strlen(value) >= HTS_URLMAXSIZE ||
          !hts_escape_typed_login(value, HTS_BUF(typed)) ||
          strlen(typed) >= HTS_URLMAXSIZE ||
          strstrcase(typed, HTS_BUNDLE_SUFFIX) != NULL ||
          !cookie_url_host(hts_typed_url_start(typed), HTS_BUF(host)))
        return bundle_fail(err, "%s, line %d: invalid url", b->file, lineno);
      if (TypedArraySize(b->urls) >= BUNDLE_LIST_MAX)
        return bundle_fail(err, "%s, line %d: more than %d url lines", b->file,
                           lineno, BUNDLE_LIST_MAX);
      if (!strlist_add(&b->urls, typed))
        return bundle_fail(err, "%s: out of memory", b->file);
    } else if (hts_span_eq(key, hts_span_of("ua"))) {
      if (b->ua != NULL)
        return bundle_fail(err, "%s, line %d: ua given twice", b->file, lineno);
      b->ua = strdupt(value);
      if (b->ua == NULL)
        return bundle_fail(err, "%s: out of memory", b->file);
    } else if (hts_span_eq(key, hts_span_of("header"))) {
      why = http_bundle_header_refusal(StringBuff(b->headers), value);
      if (why != NULL)
        return bundle_fail(err, "%s, line %d: refused header: %s", b->file,
                           lineno, why);
      if (strlen(value) + 2 > BUNDLE_HEADERS_MAX - StringLength(b->headers))
        return bundle_fail(err, "%s, line %d: the header lines pass %d bytes",
                           b->file, lineno, BUNDLE_HEADERS_MAX);
      StringCat(b->headers, value);
      StringCat(b->headers, "\r\n");
    } else if (hts_span_eq(key, hts_span_of("login"))) {
      char BIGSTK login[HTS_URLMAXSIZE];

      if (b->login != NULL)
        return bundle_fail(err, "%s, line %d: login given twice", b->file,
                           lineno);
      why = bundle_login_url(value, HTS_BUF(login));
      if (why != NULL)
        return bundle_fail(err, "%s, line %d: %s", b->file, lineno, why);
      b->login = strdupt(login);
      if (b->login == NULL)
        return bundle_fail(err, "%s: out of memory", b->file);
    } else {
      b->scope_given = HTS_TRUE;
      if (!bundle_scope_line(b, value, lineno, err))
        return HTS_FALSE;
    }
  }
  return HTS_TRUE;
}

/* Is jar_file newer than b's file, so its records win? */
static hts_boolean bundle_jar_wins(const bundle *b, const char *jar_file) {
  hts_filetime_t jt, bt;

  return jar_file != NULL && hts_file_mtime(jar_file, &jt) &&
         hts_file_mtime(b->file, &bt) &&
         (jt.sec > bt.sec || (jt.sec == bt.sec && jt.nsec > bt.nsec));
}

/* Each host here had a record skipped for a clash. */
typedef struct bundle_clashes {
  strlist hosts;
} bundle_clashes;

/* What bundle_admit needs about the bundle being read. */
typedef struct bundle_jar {
  const bundle *b;
  t_cookie *all_bundles; /* every bundle's records so far */
  t_cookie *alone;       /* the same in a jar of opt->cookie's size, or NULL */
  /* Keys kept when the jar is full: bundles' records so far, and every key a
     bundle the jar wins over names. */
  t_cookie *named;
  /* Hosts of skipped clashes, checked after every bundle loads. NULL refuses at
     once. */
  bundle_clashes *clashes;
  t_cookie *mine; /* Records no earlier bundle gave. NULL when clashes is. */
  hts_boolean jar_wins; /* A record the jar holds already wins. */
  /* This pass keeps scope entries first_entry to end_entry - 1. */
  size_t first_entry;
  size_t end_entry;
  hts_boolean give_way; /* Is a record skipped rather than the paste refused? */
  int out_of_scope;     /* records outside the scope */
  int clashed;          /* records skipped for a clash */
  int left_out;         /* records skipped by give_way */
  int admitted;         /* records let through, repeats aside */
  size_t evicted;       /* jar records dropped to make room */
} bundle_jar;
/* The cookie_filter admit callback: keep a record in the bundle's scope, and
   stop on one another bundle gives another value. */
static hts_boolean bundle_admit(cookie_filter *filter, t_cookie *cookie,
                                hts_boolean repeat, const char *name,
                                const char *value, const char *domain,
                                const char *path, const cookie_attr *attr) {
  bundle_jar *const ctx = (bundle_jar *) filter->ctx;
  char host[COOKIE_MAX_DOMAIN];
  const char *bare;
  const char *other = NULL;

  if (!bundle_keeps_domain(ctx->b, ctx->end_entry, domain, host)) {
    ctx->out_of_scope++;
    return HTS_FALSE;
  }
  bare = host[0] == '.' ? host + 1 : host;
  // an earlier pass loaded it
  if (scope_list_covers_n(&ctx->b->scope, ctx->first_entry, bare))
    return HTS_FALSE;
  if (strlen(name) > COOKIE_MAX_PAIR ||
      strlen(value) > COOKIE_MAX_PAIR - strlen(name)) {
    filter->why = "a cookie name and value pass 4096 bytes";
  } else if ((other = cookie_find_exact(ctx->all_bundles->data, name, host,
                                        path)) != NULL &&
             // only a cookie this bundle gave first may change value
             (ctx->mine != NULL
                  ? cookie_find_exact(ctx->mine->data, name, host, path) == NULL
                  : !repeat) &&
             !hts_span_eq(cookie_field(other, 6), hts_span_of(value))) {
    // outside this bundle's home, a later check decides
    if (ctx->clashes != NULL && !scope_list_covers(&ctx->b->home, bare)) {
      if (!strlist_add(&ctx->clashes->hosts, bare))
        filter->why = "out of memory";
      ctx->clashed++;
      return HTS_FALSE;
    }
    filter->why = "a cookie has another value in another bundle";
  } else if (cookie_set(ctx->all_bundles, name, value, domain, path, NULL) !=
             0) {
    // a silent skip would stop the clash check
    filter->why = "too many cookies to compare with the other bundles";
  } else if (other == NULL && ctx->mine != NULL) {
    // mine holds fewer records than all_bundles, so it has room
    (void) cookie_set(ctx->mine, name, value, domain, path, NULL);
  }
  if (filter->why == NULL && ctx->named != NULL)
    (void) cookie_set(ctx->named, name, "", domain, path, NULL);
  if (filter->why != NULL) {
    if (!ctx->give_way)
      return HTS_FALSE;
    filter->why = NULL;
    ctx->left_out++;
    return HTS_FALSE;
  }
  // a repeat found in the jar is this bundle's own first copy
  if (ctx->jar_wins && !repeat &&
      cookie_find_exact(cookie->data, name, host, path) != NULL)
    return HTS_FALSE;
  // the bundles overflow a jar without the -%K records, so the bundle is wrong
  if (ctx->alone != NULL &&
      cookie_set(ctx->alone, name, value, domain, path, attr) != 0) {
    filter->why = "the cookie jar did not store a cookie";
    return HTS_FALSE;
  }
  /* Servers write cookies.txt and may fill the jar, so a host over its share
     gives way, but never a record a bundle names. */
  if (ctx->alone != NULL &&
      !cookie_set_making_room(cookie, name, value, domain, path, attr,
                              ctx->named, &ctx->evicted)) {
    filter->why = "the cookie jar did not store a cookie";
    return HTS_FALSE;
  }
  if (!repeat)
    ctx->admitted++;
  return HTS_TRUE;
}

/* Read b's bundle from src up to its cookies, which start after line
 *cookies_line (0 when none), and set its scope. */
static hts_boolean bundle_read_head(httrackp *opt, bundle *b, text_src *src,
                                    int *cookies_line, hts_buf err) {
  const char *why = NULL;
  size_t i;

  bundle_clear(b);
  *cookies_line = 0;
  if (!bundle_parse(opt, b, src, cookies_line, err))
    return HTS_FALSE;
  for (i = 0; i < TypedArraySize(b->start_urls) && why == NULL; i++)
    why = bundle_note_url(b, TypedArrayNth(b->start_urls, i));
  for (i = 0; i < TypedArraySize(b->urls) && why == NULL; i++)
    why = bundle_note_url(b, TypedArrayNth(b->urls, i));
  if (why != NULL)
    return bundle_fail(err, "%s: %s", b->file, why);
  return HTS_TRUE;
}

/* Read b's bundle from src, set its scope, and load its cookies, comparing
   them with all_bundles. b->file names it in messages. */
static hts_boolean bundle_load_src(httrackp *opt, bundle *b, text_src *src,
                                   const char *jar_file, t_cookie *all_bundles,
                                   bundle_clashes *clashes, t_cookie *alone,
                                   t_cookie *named, hts_buf err) {
  int cookies_line;
  t_cookie *scratch = NULL;
  bundle_jar ctx;
  cookie_filter filter;

  if (!bundle_read_head(opt, b, src, &cookies_line, err))
    return HTS_FALSE;
  memset(&ctx, 0, sizeof(ctx));
  ctx.b = b;
  ctx.all_bundles = all_bundles;
  ctx.clashes = clashes;
  ctx.alone = alone;
  ctx.named = named;
  ctx.end_entry = TypedArraySize(b->scope);
  ctx.jar_wins = bundle_jar_wins(b, jar_file);
  if (clashes != NULL) {
    ctx.mine = calloct(1, sizeof(t_cookie));
    if (ctx.mine == NULL)
      return bundle_fail(err, "%s: out of memory", b->file);
    ctx.mine->max_len = sizeof(ctx.mine->data);
  }
  memset(&filter, 0, sizeof(filter));
  filter.admit = bundle_admit;
  filter.ctx = &ctx;
  filter.line = cookies_line;
  if (cookies_line != 0 && opt->cookie == NULL) {
    hts_log_print(opt, LOG_WARNING,
                  "Cookies are disabled, so the cookies of %s are not sent",
                  b->file);
    // read all the same, so -b0 does not decide whether a bundle is valid
    scratch = calloct(1, sizeof(t_cookie));
    if (scratch == NULL) {
      freet(ctx.mine);
      return bundle_fail(err, "%s: out of memory", b->file);
    }
    scratch->max_len = sizeof(scratch->data);
  }
  if (cookies_line != 0)
    cookie_load_stream(opt, scratch != NULL ? scratch : opt->cookie, src,
                       b->file, &filter);
  freet(scratch);
  freet(ctx.mine);
  if (ctx.out_of_scope != 0)
    hts_log_print(opt, LOG_WARNING,
                  "Bundle %s: %d cookie(s) outside its scope left out; a "
                  "scope line keeps them",
                  b->file, ctx.out_of_scope);
  if (ctx.clashed != 0)
    hts_log_print(
        opt, LOG_WARNING,
        "Bundle %s: %d cookie(s) left out, because another bundle gives "
        "them another value",
        b->file, ctx.clashed);
  if (ctx.evicted != 0)
    hts_log_print(opt, LOG_WARNING,
                  "Bundle %s: the cookie jar was full, so %d older cookie(s) "
                  "were dropped for its cookies",
                  b->file, (int) ctx.evicted);
  if (filter.why != NULL)
    return bundle_fail(err, "%s, line %d: %s", b->file, filter.line,
                       filter.why);
  return HTS_TRUE;
}

/* Open b's file in dir, or in opt's bundle folder when dir is NULL, setting
   b->file. NULL after an error in err, with errno set. */
static FILE *bundle_open(httrackp *opt, bundle *b, const char *dir,
                         hts_buf err) {
  FILE *fp;
  int e;

  if (dir == NULL)
    dir = StringNotEmpty(opt->bundle_dir) ? StringBuff(opt->bundle_dir)
                                          : StringBuff(opt->path_log);
  if (!bundle_path(HTS_BUF(b->file), dir, b->name)) {
    (void) bundle_fail(err, "bundle %s: the folder path is too long", b->name);
    errno = ENAMETOOLONG;
    return NULL;
  }
  fp = FOPEN(b->file, "rb");
  if (fp == NULL) {
    e = errno;
    (void) bundle_fail(err, "%s: cannot read the login bundle: %s", b->file,
                       strerror(e));
    errno = e;
  }
  return fp;
}

/* Read b's file, set its scope, and load its cookies, comparing them with
   all_bundles. */
static hts_boolean bundle_load(httrackp *opt, bundle *b, const char *jar_file,
                               t_cookie *all_bundles, bundle_clashes *clashes,
                               t_cookie *alone, t_cookie *named, hts_buf err) {
  FILE *const fp = bundle_open(opt, b, NULL, err);
  hts_boolean ok;
  text_src src;

  if (fp == NULL)
    return HTS_FALSE;
  src = text_src_file(fp);
  ok = bundle_load_src(opt, b, &src, jar_file, all_bundles, clashes, alone,
                       named, err);
  fclose(fp);
  return ok;
}

/* The cookie_filter admit callback of bundle_name_keys: note the key of a
   record in the bundle's scope, and store nothing. */
static hts_boolean bundle_note_key(cookie_filter *filter, t_cookie *cookie,
                                   hts_boolean repeat, const char *name,
                                   const char *value, const char *domain,
                                   const char *path, const cookie_attr *attr) {
  const bundle *const b = (const bundle *) filter->ctx;
  char host[COOKIE_MAX_DOMAIN];

  (void) repeat;
  (void) value;
  (void) attr;
  // a key that does not fit only lets the record go; bundle_load refuses it
  if (bundle_keeps_domain(b, TypedArraySize(b->scope), domain, host))
    (void) cookie_set(cookie, name, "", domain, path, NULL);
  return HTS_FALSE;
}

/* Add the name, domain and path of b's cookies to named when jar_file is newer
   than b, quietly: bundle_load reads b again and reports. */
static void bundle_name_keys(httrackp *opt, bundle *b, const char *jar_file,
                             t_cookie *named) {
  char err[256];
  FILE *const fp = bundle_open(opt, b, NULL, HTS_BUF(err));
  cookie_filter filter;
  text_src src;
  int cookies_line;

  if (fp == NULL)
    return;
  // a newer bundle replaces the jar's copy, which may go first
  if (!bundle_jar_wins(b, jar_file)) {
    fclose(fp);
    return;
  }
  src = text_src_file(fp);
  if (bundle_read_head(HTS_LOG_QUIET, b, &src, &cookies_line, HTS_BUF(err)) &&
      cookies_line != 0) {
    memset(&filter, 0, sizeof(filter));
    filter.admit = bundle_note_key;
    filter.ctx = b;
    filter.line = cookies_line;
    cookie_load_stream(HTS_LOG_QUIET, named, &src, b->file, &filter);
  }
  fclose(fp);
}

/* Does an entry of the list a cover an entry of the list b, or the reverse? */
static hts_boolean scope_lists_overlap(const strlist *a, const strlist *b) {
  size_t i, j;

  for (i = 0; i < TypedArraySize(*a); i++) {
    for (j = 0; j < TypedArraySize(*b); j++) {
      const char *const x = TypedArrayNth(*a, i);
      const char *const y = TypedArrayNth(*b, j);

      if (scope_covers(x, SCOPE_ENTRY_HOST(y)) ||
          scope_covers(y, SCOPE_ENTRY_HOST(x)))
        return HTS_TRUE;
    }
  }
  return HTS_FALSE;
}

static hts_boolean bundle_scopes_overlap(const bundle *a, const bundle *b) {
  return scope_lists_overlap(&a->scope, &b->scope);
}

/* Does the home of a or b overlap the other's scope? */
static hts_boolean bundle_homes_overlap(const bundle *a, const bundle *b) {
  return scope_lists_overlap(&a->home, &b->scope) ||
         scope_lists_overlap(&a->scope, &b->home);
}

static hts_boolean bundle_same_identity(const bundle *a, const bundle *b) {
  return (a->ua == NULL ? b->ua == NULL
                        : b->ua != NULL && strcmp(a->ua, b->ua) == 0) &&
         strcmp(StringBuff(a->headers), StringBuff(b->headers)) == 0;
}

/* The bundle that stands for the merged group holding i. */
static size_t bundle_group(size_t *group, size_t i) {
  while (group[i] != i)
    i = group[i] = group[group[i]];
  return i;
}

hts_boolean hts_bundle_load_all(httrackp *opt, const char *jar_file,
                                hts_buf err) {
  hts_bundle_state *const st = (hts_bundle_state *) opt->bundle_state;
  t_cookie *all_bundles;
  t_cookie *alone = NULL;
  t_cookie *named = NULL;
  bundle_clashes clashes;
  bundle *items;
  size_t n;
  size_t *group;
  hts_boolean ok = HTS_TRUE;
  size_t i, j;

  if (st == NULL)
    return HTS_TRUE;
  items = TypedArrayElts(st->items);
  n = TypedArraySize(st->items);
  memset(&clashes, 0, sizeof(clashes));
  all_bundles = calloct(1, sizeof(t_cookie));
  group = calloct(n, sizeof(size_t));
  if (opt->cookie != NULL) {
    alone = calloct(1, sizeof(t_cookie));
    named = calloct(1, sizeof(t_cookie));
  }
  if (all_bundles == NULL || group == NULL ||
      (opt->cookie != NULL && (alone == NULL || named == NULL))) {
    freet(all_bundles);
    freet(group);
    freet(alone);
    freet(named);
    return bundle_fail(err, "login bundles: out of memory");
  }
  all_bundles->max_len = sizeof(all_bundles->data);
  if (alone != NULL) {
    alone->max_len = opt->cookie->max_len;
    named->max_len = sizeof(named->data);
    // a bundle loaded first must not evict what a later one keeps from the jar
    for (i = 0; i < n; i++)
      bundle_name_keys(opt, &items[i], jar_file, named);
  }
  for (i = 0; i < n; i++)
    group[i] = i;
  for (i = 0; i < n && ok; i++)
    ok = bundle_load(opt, &items[i], jar_file, all_bundles, &clashes, alone,
                     named, err);
  // refuse a skipped clash on a site that is a bundle's home
  for (i = 0; i < TypedArraySize(clashes.hosts) && ok; i++) {
    for (j = 0; j < n && ok; j++) {
      if (scope_list_covers(&items[j].home, TypedArrayNth(clashes.hosts, i))) {
        hts_buf_printf_clip(
            err, "%s: a cookie for %s has another value in another bundle",
            items[j].file, TypedArrayNth(clashes.hosts, i));
        ok = HTS_FALSE;
      }
    }
  }
  // the log backstop hides a bundle's tokens and url-line passwords too
  for (i = 0; i < n && ok; i++) {
    for (j = 0; j < TypedArraySize(items[i].urls); j++)
      hts_secret_add_login(opt, TypedArrayNth(items[i].urls, j));
    hts_secret_add_headers(opt, StringBuff(items[i].headers));
  }
  for (i = 0; i < n && ok; i++) {
    for (j = i + 1; j < n && ok; j++) {
      const bundle *const a = &items[i];
      const bundle *const b = &items[j];

      if (!bundle_scopes_overlap(a, b))
        continue;
      if (!bundle_same_identity(a, b) && bundle_homes_overlap(a, b)) {
        hts_buf_printf_clip(err,
                            "%s and %s cover the same site with a different "
                            "user agent or headers",
                            a->file, b->file);
        ok = HTS_FALSE;
      } else {
        group[bundle_group(group, j)] = bundle_group(group, i);
      }
    }
  }
  // an https URL in any merged bundle makes the headers of all https-only
  for (i = 0; i < n; i++) {
    if (items[i].https_only)
      items[bundle_group(group, i)].https_only = HTS_TRUE;
  }
  for (i = 0; i < n; i++)
    items[i].https_only = items[bundle_group(group, i)].https_only;
  freet(group);
  freet(all_bundles);
  strlist_free(&clashes.hosts);
  freet(alone);
  // a reload removes these first, so a cookie a bundle no longer has goes
  freet(st->named);
  st->named = named;
  return ok;
}

const char *hts_bundle_url(httrackp *opt, size_t i) {
  const hts_bundle_state *const st = (hts_bundle_state *) opt->bundle_state;
  size_t k;

  for (k = 0; st != NULL && k < TypedArraySize(st->items); k++) {
    const bundle *const b = &TypedArrayNth(st->items, k);

    if (i < TypedArraySize(b->urls))
      return TypedArrayNth(b->urls, i);
    i -= TypedArraySize(b->urls);
  }
  return NULL;
}

/* The first bundle whose scope holds adr's host, or NULL. */
static const bundle *bundle_of_host(httrackp *opt, const char *adr) {
  const hts_bundle_state *const st = (hts_bundle_state *) opt->bundle_state;
  char host[COOKIE_MAX_DOMAIN];
  size_t i;

  if (st == NULL || !cookie_host(adr, HTS_SIZED(host)))
    return NULL;
  for (i = 0; i < TypedArraySize(st->items); i++) {
    if (bundle_in_scope(&TypedArrayNth(st->items, i), host))
      return &TypedArrayNth(st->items, i);
  }
  return NULL;
}

void hts_bundle_identity(httrackp *opt, const char *adr,
                         struct hts_slot_strings *slot, htsrequest *req) {
  const bundle *const b = bundle_of_host(opt, adr);

  if (b == NULL)
    return;
  if (b->ua != NULL) {
    StringCopy(slot->user_agent, b->ua);
    req->user_agent = StringBuff(slot->user_agent);
    req->user_agent_send = HTS_TRUE;
  }
  if (StringNotEmpty(b->headers) &&
      (!b->https_only || hts_starts_with_ci(adr, "https://"))) {
    StringCopyS(slot->headers, b->headers);
    req->headers = StringBuff(slot->headers);
  }
}

void hts_bundle_login(httrackp *opt, const char *adr, const char **bundle_name,
                      const char **login) {
  const bundle *const b = bundle_of_host(opt, adr);

  *bundle_name = b != NULL ? b->name : NULL;
  *login = b != NULL ? b->login : NULL;
}

void hts_bundle_start_url(httrackp *opt, const char *adr, hts_buf url) {
  const bundle *const b = bundle_of_host(opt, adr);
  char BIGSTK bare[HTS_URLMAXSIZE * 2];
  const char *start;

  url.p[0] = '\0';
  if (b == NULL || TypedArraySize(b->start_urls) == 0)
    return;
  start = hts_typed_url_start(TypedArrayNth(b->start_urls, 0));
  if (*start == '\0')
    return;
  hts_buf_printf_clip(url, "%s%s", login_start(start) == start ? "http://" : "",
                      hts_url_drop_login(HTS_BUF(bare), start, HTS_URL_TYPED));
}

typedef enum live_login_kind {
  LIVE_LOGIN_COOKIE,
  LIVE_LOGIN_RELOAD
} live_login_kind;

/* One hts_add_cookie() or hts_reload_bundles() request. */
typedef struct live_login_op {
  live_login_kind kind;
  char *name, *value, *domain, *path; /* owned, NULL for a reload */
  cookie_attr attr;
} live_login_op;

typedef TypedArray(live_login_op) live_login_ops;

/* opt->live_login: the queue, and what the reloads gave. Under state.lock. */
typedef struct live_login_state {
  live_login_ops ops;
  unsigned int reloads_done;
  hts_boolean reload_ok; /* Did the last finished reload load? */
  char reload_error[512];
} live_login_state;

static void live_login_op_free(live_login_op *op) {
  freet(op->name);
  freet(op->value);
  freet(op->domain);
  freet(op->path);
}

static void live_login_ops_free(live_login_ops *ops) {
  size_t i;

  for (i = 0; i < TypedArraySize(*ops); i++)
    live_login_op_free(&TypedArrayNth(*ops, i));
  TypedArrayFree(*ops);
}

/* opt's state, made on first use, or NULL out of memory. The caller holds
   state.lock. */
static live_login_state *live_login_state_of(httrackp *opt) {
  live_login_state *st = (live_login_state *) opt->live_login;

  if (st == NULL) {
    st = calloct(1, sizeof(*st));
    if (st != NULL)
      st->reload_ok = HTS_TRUE;
    opt->live_login = st;
  }
  return st;
}

/* Queue op for the engine thread, which then owns its strings. */
static hts_live_result live_login_push(httrackp *opt, live_login_op *op) {
  live_login_state *st;
  hts_live_result res = HTS_LIVE_NOT_LIVE;

  hts_mutexlock(&opt->state.lock);
  if (opt->state._hts_in_mirror &&
      (op->kind != LIVE_LOGIN_COOKIE || opt->accept_cookie)) {
    st = live_login_state_of(opt);
    res = st != NULL && TypedArrayPush(st->ops, *op) ? HTS_LIVE_OK
                                                     : HTS_LIVE_BAD_VALUE;
  }
  hts_mutexrelease(&opt->state.lock);
  if (res != HTS_LIVE_OK)
    live_login_op_free(op);
  return res;
}

/* The fields of hts_cookie a caller must give, up to expires. */
#define HTS_COOKIE_MIN (offsetof(hts_cookie, expires) + sizeof(int64_t))

/* Does domain, as the jar stores it and cookies.txt writes it, load back as
   the same host? */
static hts_boolean cookie_domain_loads_back(const char *domain,
                                            hts_boolean host_only) {
  char host[COOKIE_MAX_DOMAIN];
  char again[COOKIE_MAX_DOMAIN];
  const char *bare;

  if (!cookie_host(domain, host, sizeof(host)))
    return HTS_FALSE;
  bare = host + (host[0] == '.');
  // a domain cookie's line gets a leading dot, and '#' starts a comment line
  return bare[0] != '\0' && bare[0] != '.' && bare[0] != '#' &&
         strlen(bare) < COOKIE_MAX_DOMAIN - (host_only ? 0 : 1) &&
         cookie_host(bare, again, sizeof(again)) && strcmp(again, bare) == 0;
}

/* Can these fields enter the jar and load back from cookies.txt? domain and
   path are not NULL. */
static hts_boolean cookie_usable(const char *name, const char *value,
                                 const char *domain, const char *path,
                                 hts_boolean host_only) {
  return name != NULL && value != NULL && name[0] != '\0' && path[0] == '/' &&
         strlen(path) < COOKIE_MAX_PATH &&
         cookie_domain_loads_back(domain, host_only) &&
         strchr(name, ';') == NULL && strchr(value, ';') == NULL &&
         !hts_span_has_control(hts_span_of(name), "") &&
         !hts_span_has_control(hts_span_of(value), "") &&
         !hts_span_has_control(hts_span_of(domain), "") &&
         !hts_span_has_control(hts_span_of(path), "") &&
         cookie_fields_ok(name, value, domain, path);
}

/* See httrack-library.h. */
HTSEXT_API hts_live_result hts_add_cookie(httrackp *opt,
                                          const hts_cookie *cookie) {
  hts_cookie c;
  live_login_op op;

  if (opt == NULL)
    return HTS_LIVE_NOT_LIVE;
  if (cookie == NULL || cookie->size < HTS_COOKIE_MIN)
    return HTS_LIVE_BAD_VALUE;
  memset(&c, 0, sizeof(c));
  memcpy(&c, cookie, hts_min_size(cookie->size, sizeof(c)));
  if (c.path == NULL || c.path[0] == '\0')
    c.path = "/";
  if (c.domain == NULL ||
      !cookie_usable(c.name, c.value, c.domain, c.path, c.host_only))
    return HTS_LIVE_BAD_VALUE;
  memset(&op, 0, sizeof(op));
  op.kind = LIVE_LOGIN_COOKIE;
  op.attr.host_only = c.host_only ? HTS_TRUE : HTS_FALSE;
  op.attr.secure = c.secure ? HTS_TRUE : HTS_FALSE;
  op.attr.http_only = c.http_only ? HTS_TRUE : HTS_FALSE;
  op.attr.expires = c.expires;
  op.name = strdupt(c.name);
  op.value = strdupt(c.value);
  op.domain = strdupt(c.domain);
  op.path = strdupt(c.path);
  if (op.name == NULL || op.value == NULL || op.domain == NULL ||
      op.path == NULL) {
    live_login_op_free(&op);
    return HTS_LIVE_BAD_VALUE;
  }
  return live_login_push(opt, &op);
}

/* See httrack-library.h. */
HTSEXT_API hts_live_result hts_reload_bundles(httrackp *opt) {
  live_login_op op;

  if (opt == NULL)
    return HTS_LIVE_NOT_LIVE;
  memset(&op, 0, sizeof(op));
  op.kind = LIVE_LOGIN_RELOAD;
  return live_login_push(opt, &op);
}

/* See httrack-library.h. */
HTSEXT_API hts_boolean hts_reload_status(httrackp *opt, unsigned int *done,
                                         char *error, size_t error_size) {
  const live_login_state *st;
  hts_boolean ok;

  if (opt == NULL)
    return HTS_FALSE;
  hts_mutexlock(&opt->state.lock);
  st = (const live_login_state *) opt->live_login;
  ok = st == NULL || st->reload_ok;
  if (done != NULL)
    *done = st != NULL ? st->reloads_done : 0;
  if (error != NULL && error_size != 0)
    (void) strclipbuff(error, error_size, st != NULL ? st->reload_error : "");
  hts_mutexrelease(&opt->state.lock);
  return ok;
}

/* Remove from jar every record whose key is in keys. */
static void jar_remove_keys(t_cookie *jar, t_cookie *keys) {
  char *rec;

  for (rec = keys->data; *rec != '\0'; rec = cookie_nextfield(rec)) {
    char domain[COOKIE_MAX_DOMAIN];
    char path[COOKIE_MAX_PATH];
    char name[COOKIE_MAX_PAIR + 1];

    (void) cookie_remove(jar, cookie_get(HTS_SIZED(name), rec, 5),
                         cookie_get(HTS_SIZED(domain), rec, 0),
                         cookie_get(HTS_SIZED(path), rec, 2));
  }
}

/* Read the bundles again into a new state. On failure, put the old state and
   the jar's records back, and write why into err. */
static hts_boolean bundle_reload(httrackp *opt, hts_buf err) {
  hts_bundle_state *const old = (hts_bundle_state *) opt->bundle_state;
  t_cookie *saved = NULL;
  hts_boolean ok = HTS_TRUE;
  size_t i, j;

  err.p[0] = '\0';
  if (old == NULL)
    return bundle_fail(err, "no login bundle to reload");
  opt->bundle_state = NULL;
  for (i = 0; i < TypedArraySize(old->items) && ok; i++) {
    const bundle *const b = &TypedArrayNth(old->items, i);

    for (j = 0; j < TypedArraySize(b->start_urls) && ok; j++)
      ok = bundle_add(opt, b->name, TypedArrayNth(b->start_urls, j));
  }
  if (ok && opt->cookie != NULL) {
    saved = malloct(sizeof(*saved));
    ok = saved != NULL;
    if (ok)
      memcpy(saved->data, opt->cookie->data, sizeof(saved->data));
  }
  if (!ok)
    hts_buf_cpy(err, "out of memory");
  else {
    // only with a saved copy, so a failed load can put the records back
    if (saved != NULL && old->named != NULL)
      jar_remove_keys(opt->cookie, old->named);
    // a NULL jar file lets the bundle's records replace the jar's
    ok = hts_bundle_load_all(opt, NULL, err);
  }
  if (ok) {
    bundle_state_free(old);
  } else {
    if (saved != NULL)
      memcpy(opt->cookie->data, saved->data, sizeof(saved->data));
    hts_bundle_free(opt);
    opt->bundle_state = old;
  }
  freet(saved);
  return ok;
}

void hts_live_login_apply(httrackp *opt) {
  live_login_state *st;
  live_login_ops ops;
  size_t i;

  memset(&ops, 0, sizeof(ops));
  hts_mutexlock(&opt->state.lock);
  st = (live_login_state *) opt->live_login;
  if (st != NULL) {
    ops = st->ops;
    memset(&st->ops, 0, sizeof(st->ops));
  }
  hts_mutexrelease(&opt->state.lock);
  for (i = 0; i < TypedArraySize(ops); i++) {
    const live_login_op *const op = &TypedArrayNth(ops, i);

    if (op->kind == LIVE_LOGIN_RELOAD) {
      char err[sizeof(st->reload_error)];
      const hts_boolean ok = bundle_reload(opt, HTS_BUF(err));

      if (ok)
        hts_log_print(opt, LOG_NOTICE, "Login bundles reloaded");
      else
        hts_log_print(opt, LOG_ERROR,
                      "Login bundle reload: %s. The previous bundles stay.",
                      err);
      hts_mutexlock(&opt->state.lock);
      st->reloads_done++;
      st->reload_ok = ok;
      (void) strclipbuff(st->reload_error, sizeof(st->reload_error), err);
      hts_mutexrelease(&opt->state.lock);
    } else if (opt->cookie == NULL) {
      hts_log_print(opt, LOG_WARNING,
                    "Cookies are disabled, so cookie %s is not added",
                    op->name);
    } else {
      // the logs hide the value, as they hide a bundle's tokens
      hts_secret_add(opt, hts_span_of(op->value), HTS_SECRET_HEADER);
      if (cookie_set(opt->cookie, op->name, op->value, op->domain, op->path,
                     &op->attr) == 0)
        hts_log_print(opt, LOG_NOTICE, "Cookie %s for %s added by user",
                      op->name, op->domain);
      else
        hts_log_print(opt, LOG_WARNING,
                      "The cookie jar is full, so cookie %s is not added",
                      op->name);
    }
  }
  live_login_ops_free(&ops);
}

void hts_live_login_drop_locked(httrackp *opt) {
  live_login_state *const st = (live_login_state *) opt->live_login;
  size_t i;

  if (st == NULL)
    return;
  for (i = 0; i < TypedArraySize(st->ops); i++) {
    if (TypedArrayNth(st->ops, i).kind == LIVE_LOGIN_RELOAD) {
      st->reloads_done++;
      st->reload_ok = HTS_FALSE;
      strcpybuff(st->reload_error, "the mirror ended first");
    }
  }
  live_login_ops_free(&st->ops);
}

void hts_live_login_free(httrackp *opt) {
  live_login_state *st;

  hts_mutexlock(&opt->state.lock);
  st = (live_login_state *) opt->live_login;
  opt->live_login = NULL;
  hts_mutexrelease(&opt->state.lock);
  if (st != NULL) {
    live_login_ops_free(&st->ops);
    freet(st);
  }
}

/* See httrack-library.h. */
HTSEXT_API hts_boolean hts_registrable_domain(const char *host, char *out,
                                              size_t size) {
  char dom[COOKIE_MAX_DOMAIN];
  const char *reg;
  size_t len;

  if (out == NULL || size == 0)
    return HTS_FALSE;
  out[0] = '\0';
  if (host == NULL)
    return HTS_FALSE;
  len = strlen(host);
  if (len != 0 && host[len - 1] == '.')
    len--;
  if (len == 0 || !hts_buf_put_span(HTS_BUF(dom), hts_span_at(host, len)))
    return HTS_FALSE;
  hts_lowcase(dom);
  if (hts_host_is_address(hts_span_at(dom, len)))
    return HTS_FALSE;
  reg = hts_psl_registrable_domain(dom);
  if (reg == NULL || strlen(reg) >= size)
    return HTS_FALSE;
  strlcpybuff(out, reg, size);
  return HTS_TRUE;
}

/* See httrack-library.h. */
HTSEXT_API const char *hts_bundle_name_refusal(const char *name) {
  return name != NULL ? bundle_name_refusal(name)
                      : "invalid login bundle name: none given";
}

HTSEXT_API hts_boolean hts_bundle_cookie_in_scope(const char *const *urls,
                                                  size_t nurls,
                                                  const char *cookie_domain) {
  char host[COOKIE_MAX_DOMAIN];
  const char *why = NULL;
  hts_boolean keeps;
  bundle b;
  size_t i;

  if (urls == NULL || cookie_domain == NULL)
    return HTS_FALSE;
  memset(&b, 0, sizeof(b));
  StringInit(b.headers);
  for (i = 0; i < nurls && why == NULL; i++) {
    char url[HTS_URLMAXSIZE];
    char name[HTS_BUNDLE_NAME_MAX];

    if (urls[i] == NULL || !hts_buf_try_cpy(HTS_BUF(url), urls[i]))
      why = "invalid url";
    else
      why = bundle_cut(url, HTS_BUF(name));
    if (why == NULL)
      why = bundle_note_url(&b, url);
  }
  keeps = why == NULL &&
          bundle_keeps_domain(&b, TypedArraySize(b.scope), cookie_domain, host);
  bundle_clear(&b);
  StringFree(b.headers);
  return keeps;
}

/* Add name to names unless it is there. HTS_FALSE when out of
   memory. */
static hts_boolean names_add_once(strlist *names, const char *name) {
  size_t i;

  for (i = 0; i < TypedArraySize(*names); i++) {
    if (strcmp(TypedArrayNth(*names, i), name) == 0)
      return HTS_TRUE;
  }
  return strlist_add(names, name);
}

/* Add to *names the bundle that the start URL url names, if any. Returns NULL,
   or why the crawl refuses url. */
static const char *names_note(strlist *names, const char *url) {
  char copy[HTS_URLLIST_LINE_SIZE];
  char name[HTS_BUNDLE_NAME_MAX];
  const char *why;

  strcpybuff(copy, url);
  why = bundle_cut(copy, HTS_BUF(name));
  if (why == NULL && name[0] != '\0' && !names_add_once(names, name))
    why = "out of memory";
  return why;
}

/* Add to *names the bundles the words of urls name, as the command line reads
   them. Returns NULL, or why the crawl refuses a word. */
static const char *names_note_words(strlist *names, const char *urls) {
  char *copy = strdupt(urls);
  char *a = copy;
  const char *why = NULL;

  if (copy == NULL)
    return "out of memory";
  a += strspn(a, HTS_REALSPACES);
  while (why == NULL && *a != '\0') {
    /* the crawl refuses a longer word */
    char word[HTS_URLMAXSIZE];

    if (!hts_scan_token(&a, word, sizeof(word)))
      why = "address too long";
    else if (hts_is_quoted(hts_span_of(word)))
      why = "address is quoted";
    else if (strcmp(word, HTS_NOPARAM) == 0)
      why = "address is (none)";
    /* the crawl reads -& as -%, and -- and + as aliases, and an option may
       take the next word */
    else if (strncmp(word, "-&", 2) == 0 || strncmp(word, "--", 2) == 0 ||
             strcmp(word, "+") == 0 || hts_rule_would_be_read_as_opt(word))
      why = "address list holds an option";
    else if (word[0] != '+' && word[0] != '-')
      why = names_note(names, word);
  }
  freet(copy);
  return why;
}

/* Add to *names the bundles the lines of the -%L file path name. Returns NULL,
   or why the file cannot be read or the crawl refuses a line. */
static const char *names_note_file(strlist *names, const char *path,
                                   hts_buf errbuf) {
  char *buff;
  size_t size;
  size_t pos = 0;
  const char *why = hts_urllist_load(path, &buff, &size, errbuf);

  while (why == NULL) {
    char line[HTS_URLLIST_LINE_SIZE];
    const hts_urllist_status status =
        hts_urllist_next(hts_span_at(buff, size), &pos, line);

    if (status == HTS_URLLIST_END)
      break;
    /* the crawl drops these lines rather than refuse them */
    if (status == HTS_URLLIST_LINE && !hts_is_quoted(hts_span_of(line)))
      why = names_note(names, line);
  }
  freet(buff);
  return why;
}

HTSEXT_API int hts_bundle_names_in_use(const char *urls, const char *list_file,
                                       char ***names, char *error,
                                       size_t error_size) {
  return hts_bundle_names_in_use_checked(urls, list_file, names, error,
                                         error_size);
}

HTSEXT_API int hts_bundle_names_in_use_checked(const char *urls,
                                               const char *list_file,
                                               char ***names, char *error,
                                               size_t error_size) {
  strlist list = EMPTY_TYPED_ARRAY;
  char errbuf[HTS_STRERROR_SIZE];
  const char *why = NULL;

  if (error != NULL && error_size != 0)
    error[0] = '\0';
  if (names == NULL)
    why = "no names pointer";
  else
    *names = NULL;
  if (why == NULL && urls != NULL)
    why = names_note_words(&list, urls);
  if (why == NULL && list_file != NULL)
    why = names_note_file(&list, list_file, HTS_BUF(errbuf));
  // room for the NULL terminator
  if (why == NULL && !TypedArrayReserve(list, 1))
    why = "out of memory";
  if (why != NULL) {
    strlist_free(&list);
    if (error != NULL && error_size != 0)
      strlncatbuff(error, why, error_size, error_size - 1);
    return -1;
  }
  TypedArrayTail(list) = NULL;
  *names = TypedArrayElts(list);
  return (int) TypedArraySize(list);
}

HTSEXT_API void hts_bundle_names_free(char **names) {
  size_t i;

  if (names == NULL)
    return;
  for (i = 0; names[i] != NULL; i++)
    freet(names[i]);
  freet(names);
}

/* A paste holds fewer bytes than this. */
#define PASTE_MAX (256 * 1024)

/* A cURL command holds at most this many words. */
#define PASTE_WORDS_MAX 1024

HTS_STATIC_ASSERT(HTS_PASTE_NAME_SIZE == HTS_BUNDLE_NAME_MAX, paste_name_size);
HTS_STATIC_ASSERT(HTS_PASTE_URL_SIZE == HTS_CDLMAXSIZE, paste_url_size);

/* What a pasted cURL command gives. */
typedef struct paste_curl {
  strlist words;
  const char *url;  /* the URL word, or NULL */
  const char *ua;   /* the User-Agent, or NULL */
  const char *auth; /* the whole Authorization header line, or NULL */
  String cookies;   /* the Cookie header and -b values, joined by ';' */
  char why[96];     /* a refusal naming an option */
} paste_curl;

/* Is c a byte bash keeps as it is outside quotes? */
static hts_boolean curl_plain_byte(unsigned char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') || strchr("-_./:=@,+%", c) != NULL || c >= 0x80;
}

/* The length of a backslash-newline join at p, or 0 when there is none. */
static size_t curl_join(const char *p) {
  if (p[0] != '\\')
    return 0;
  if (p[1] == '\n')
    return 2;
  return p[1] == '\r' && p[2] == '\n' ? 3 : 0;
}

/* The value of the hex digits of s, or -1. */
static long curl_hex_run(hts_span s) {
  long v = 0;
  size_t i;

  for (i = 0; i < s.len; i++) {
    const int d = hts_ehexh(s.p[i]);

    if (d < 0)
      return -1;
    v = v * 16 + d;
  }
  return v;
}

/* The value of the n hex digits at p, or -1 when fewer remain. */
static long curl_hex_at(const char *p, size_t n) {
  const hts_span s = hts_span_at(p, strnlen(p, n));

  return s.len == n ? curl_hex_run(s) : -1;
}

/* Decode the $'...' body at *pp, past the opening quote, into dst at *len,
   and leave *pp past the closing quote. Only the escapes Chrome and Firefox
   write are read, and none decodes to more bytes than it takes. NULL, or why
   it is refused. */
static const char *curl_ansi_quote(const char **pp, char *dst, size_t *len) {
  static const char digits[] = "an escape in $'...' lacks its hex digits";
  const char *p = *pp;

  while (*p != '\'') {
    long cp;

    if (*p == '\0')
      return "a quote is not closed";
    if (*p != '\\') {
      dst[(*len)++] = *p++;
      continue;
    }
    p++;
    switch (*p) {
    case '\\':
    case '\'':
      cp = (unsigned char) *p++;
      break;
    case 'n':
    case 'r':
    case 't':
      cp = *p == 'n' ? '\n' : *p == 'r' ? '\r' : '\t';
      p++;
      break;
    case 'x':
      if ((cp = curl_hex_at(p + 1, 2)) < 0)
        return digits;
      p += 3;
      if (cp == 0)
        return "the text holds a NUL byte";
      dst[(*len)++] = (char) cp; // a raw byte, as bash gives it
      continue;
    case 'u':
      if ((cp = curl_hex_at(p + 1, 4)) < 0)
        return digits;
      p += 5;
      // Firefox writes a character past U+FFFF as two UTF-16 halves
      if (cp >= 0xd800 && cp <= 0xdbff && p[0] == '\\' && p[1] == 'u') {
        const long low = curl_hex_at(p + 2, 4);

        if (low >= 0xdc00 && low <= 0xdfff) {
          cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
          p += 6;
        }
      }
      break;
    default:
      return "$'...' holds an escape no browser writes";
    }
    if (cp == 0)
      return "the text holds a NUL byte";
    if (cp >= 0xd800 && cp <= 0xdfff)
      return "an escape in $'...' is out of range";
    {
      char enc[5];
      const size_t n = hts_writeUTF8((hts_UCS4) cp, HTS_BUF(enc));

      memcpy(dst + *len, enc, n);
      *len += n;
    }
  }
  *pp = p + 1;
  return NULL;
}

/* Split the bash command s into c->words, accepting '...' and $'...' quotes
   and backslash-newline joins alone. NULL, or why it is refused. */
static const char *curl_split(const char *s, paste_curl *c) {
  // no word decodes to more bytes than s holds
  char *word = malloct(strlen(s) + 1);
  const char *p = s;
  const char *why = NULL;

  if (word == NULL)
    return "out of memory";
  while (why == NULL) {
    size_t len = 0, n;

    for (;;) {
      if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
        p++;
      else if ((n = curl_join(p)) != 0)
        p += n;
      else
        break;
    }
    if (*p == '\0')
      break;
    while (why == NULL && *p != '\0' && strchr(HTS_BLANKS, *p) == NULL) {
      if (*p == '\'') {
        const char *const end = strchr(p + 1, '\'');

        if (end == NULL) {
          why = "a quote is not closed";
        } else {
          memcpy(word + len, p + 1, (size_t) (end - p - 1));
          len += (size_t) (end - p - 1);
          p = end + 1;
        }
      } else if (p[0] == '$' && p[1] == '\'') {
        p += 2;
        why = curl_ansi_quote(&p, word, &len);
      } else if ((n = curl_join(p)) != 0) {
        p += n;
      } else if (curl_plain_byte((unsigned char) *p)) {
        word[len++] = *p++;
      } else {
        why = "the text holds shell syntax other than '...' and $'...' quotes";
      }
    }
    if (why != NULL)
      break;
    word[len] = '\0';
    if (hts_span_has_control(hts_span_at(word, len), "\t"))
      why = "the text holds a control byte";
    else if (TypedArraySize(c->words) >= PASTE_WORDS_MAX)
      why = "the command has too many words";
    else if (!strlist_add(&c->words, word))
      why = "out of memory";
  }
  freet(word);
  return why;
}

/* Read the header line h into c. */
static void curl_header(paste_curl *c, const char *h) {
  const size_t nlen = strcspn(h, ":");
  const char *value = h + nlen;

  if (*value == '\0')
    return; // "Name;" sends an empty header, which carries nothing here
  value++;
  value += strspn(value, " \t");
  if (nlen == strlen("Cookie") && hts_starts_with_ci(h, "Cookie")) {
    StringCat(c->cookies, value);
    StringCat(c->cookies, ";");
  } else if (nlen == strlen("User-Agent") &&
             hts_starts_with_ci(h, "User-Agent")) {
    c->ua = value;
  } else if (nlen == strlen("Authorization") &&
             hts_starts_with_ci(h, "Authorization")) {
    c->auth = *value != '\0' ? h : NULL;
  }
}

/* Read the curl options of c->words, whose first is "curl". NULL, or why they
   are refused. */
static const char *curl_options(paste_curl *c) {
  static const char *const no_arg[] = {
      "--compressed", "--insecure", "-k",         "-s",
      "--silent",     "-L",         "--location", "-i",
      "--include",    "-v",         "--verbose",  "-g",
      "--globoff",    "-I",         "--head",     "--http1.0",
      "--http1.1",    "--http2",    "--http3",    "--http2-prior-knowledge"};
  static const char *const skip_arg[] = {
      "-X",         "--request",     "-d",           "--data",
      "--data-raw", "--data-binary", "--data-ascii", "--data-urlencode",
      "-e",         "--referer",     "-F",           "--form"};
  size_t i, k;

  for (i = 1; i < TypedArraySize(c->words); i++) {
    const char *const w = TypedArrayNth(c->words, i);
    const char *const arg = i + 1 < TypedArraySize(c->words)
                                ? TypedArrayNth(c->words, i + 1)
                                : NULL;
    hts_boolean known = HTS_FALSE;

    if (w[0] != '-' || strcmp(w, "--url") == 0) {
      if (w[0] == '-') {
        if (arg == NULL)
          return "--url has no value";
        i++;
      }
      if (c->url != NULL)
        return "the command holds more than one URL";
      c->url = TypedArrayNth(c->words, i);
      continue;
    }
    for (k = 0; k < sizeof(no_arg) / sizeof(no_arg[0]) && !known; k++)
      known = strcmp(w, no_arg[k]) == 0;
    if (known)
      continue;
    for (k = 0; k < sizeof(skip_arg) / sizeof(skip_arg[0]) && !known; k++)
      known = strcmp(w, skip_arg[k]) == 0;
    known = known || strcmp(w, "-H") == 0 || strcmp(w, "--header") == 0 ||
            strcmp(w, "-b") == 0 || strcmp(w, "--cookie") == 0 ||
            strcmp(w, "-A") == 0 || strcmp(w, "--user-agent") == 0;
    if (!known) {
      // the name alone, because "-bSID=x" or "--opt=x" glue a value to it
      int shown = w[1] == '-' ? (int) strcspn(w, "=") : 2;

      if (shown > 32)
        shown = 32;
      snprintf(c->why, sizeof(c->why),
               "the command holds the unknown curl option %.*s%s", shown, w,
               w[shown] != '\0' && w[shown] != '=' ? "..." : "");
      return c->why;
    }
    if (arg == NULL)
      return "an option has no value";
    if (strcmp(w, "-H") == 0 || strcmp(w, "--header") == 0) {
      curl_header(c, arg);
    } else if (strcmp(w, "-b") == 0 || strcmp(w, "--cookie") == 0) {
      if (strchr(arg, '=') == NULL)
        return "-b names a file, not cookies";
      StringCat(c->cookies, arg);
      StringCat(c->cookies, ";");
    } else if (strcmp(w, "-A") == 0 || strcmp(w, "--user-agent") == 0) {
      c->ua = arg;
    }
    i++;
  }
  if (c->url == NULL)
    return "the command holds no URL";
  return NULL;
}

/* Is the paste at s a cURL command? */
static hts_boolean paste_is_curl(const char *s) {
  s += strspn(s, HTS_BLANKS);
  return strncmp(s, "curl", 4) == 0 &&
         (s[4] == ' ' || s[4] == '\t' || curl_join(s + 4) != 0);
}

/* Copy the cookies.txt paste s into out line for line, comments blanked. */
static void paste_records(const char *s, String *out) {
  static const char httponly[] = "#HttpOnly_";

  while (*s != '\0') {
    size_t len = strcspn(s, "\n");
    const size_t next = len + (s[len] == '\n');

    if (len > 0 && s[len - 1] == '\r')
      len--;
    if (strspn(s, " \t") < len &&
        (s[0] != '#' || strncmp(s, httponly, sizeof(httponly) - 1) == 0))
      StringMemcat(*out, s, len);
    if (s[next - 1] == '\n')
      StringCat(*out, "\n");
    s += next;
  }
}

/* Does s hold a bidi control, U+202A to U+202E or U+2066 to U+2069, which
   could make the preview show another text? */
static hts_boolean paste_has_bidi(hts_span s) {
  size_t i;

  for (i = 0; i + 2 < s.len; i++) {
    const unsigned char a = (unsigned char) s.p[i],
                        b = (unsigned char) s.p[i + 1],
                        c = (unsigned char) s.p[i + 2];

    if (a == 0xe2 && ((b == 0x80 && c >= 0xaa && c <= 0xae) ||
                      (b == 0x81 && c >= 0xa6 && c <= 0xa9)))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Set up b as a bundle whose only start URL is url. HTS_FALSE when out of
   memory. */
static hts_boolean paste_bundle(bundle *b, const char *name, const char *url) {
  memset(b, 0, sizeof(*b));
  StringInit(b->headers);
  strcpybuff(b->name, name);
  snprintf(b->file, sizeof(b->file), "%s.hts", name);
  return strlist_add(&b->start_urls, url);
}

static void paste_bundle_free(bundle *b) {
  bundle_clear(b);
  strlist_free(&b->start_urls);
  StringFree(b->headers);
}

/* Store the cookie pairs of c in jar as document.cookie pairs of url, bound
   to its registrable domain, or to its host alone when the name starts with
   "__Host-". NULL, or why they are refused. */
static const char *paste_curl_cookies(httrackp *opt, t_cookie *jar,
                                      const paste_curl *c, const char *url) {
  char host[COOKIE_MAX_DOMAIN];
  cookie_attr attr;
  const char *const domain = cookie_flat_bind(url, HTS_BUF(host), &attr);
  const char *why = domain == NULL ? "the address has no host" : NULL;
  hts_span rest = hts_span_of(StringBuff(c->cookies)), name, value;
  String pair = STRING_EMPTY;
  int ignored = 0;

  while (why == NULL && hts_param_next(&rest, ';', &name, &value)) {
    name = hts_span_trim(name, " ", " ");
    value = hts_span_trim(value, " ", " ");
    if (hts_span_empty(name) && !hts_span_present(value))
      continue;
    if (hts_span_find(name, '\t') < name.len ||
        hts_span_find(value, '\t') < value.len) {
      why = "a cookie holds a TAB";
    } else if (hts_span_empty(name) || !hts_span_present(value)) {
      why = "a cookie in the paste has no name";
    } else {
      // "g = h" is the cookie g, as a browser reads it
      StringCopySpan(&pair, name);
      if (cookie_find_exact(jar->data, StringBuff(pair),
                            cookie_flat_host_only(StringBuff(pair)) ? host
                                                                    : domain,
                            "/") != NULL)
        continue; // a browser lists the most specific path first, so it wins
      StringAddchar(pair, '=');
      StringCatSpan(&pair, value);
      if (!cookie_flat_pair(opt, jar, StringBuffRW(pair), host, domain, &attr,
                            "the paste", &ignored))
        why = "the cookies of the paste do not fit in a bundle";
    }
  }
  StringFree(pair);
  return why;
}

/* The number of records in jar. */
static int paste_jar_count(const t_cookie *jar) {
  const char *a;
  int n = 0;

  for (a = strchr(jar->data, '\n'); a != NULL; a = strchr(a + 1, '\n'))
    n++;
  return n;
}

/* Does a scope line give back each of b's scope entries? */
static hts_boolean paste_scope_round_trips(const bundle *b) {
  char entry[SCOPE_ENTRY_SIZE];
  size_t i;

  for (i = 0; i < TypedArraySize(b->scope); i++) {
    if (bundle_scope_entry(SCOPE_ENTRY_HOST(TypedArrayNth(b->scope, i)),
                           entry) != NULL ||
        strcmp(entry, TypedArrayNth(b->scope, i)) != 0)
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Copy into entry the scope entry of host: its registrable domain, or the
   address itself. HTS_FALSE when no scope line can name it. */
static hts_boolean paste_host_entry(hts_span host,
                                    char entry[SCOPE_ENTRY_SIZE]) {
  char given[HTS_URLMAXSIZE];
  char folded[COOKIE_MAX_DOMAIN];
  const char *reg;

  host = hts_span_trim(host, "", ".");
  if (hts_span_first(host) == '.')
    host = hts_span_skip(host, 1);
  if (host.len == 0 || !hts_buf_put_span(HTS_BUF(given), host))
    return HTS_FALSE;
  if (!cookie_host(given, HTS_SIZED(folded)))
    return HTS_FALSE;
  reg = hts_host_is_address(hts_span_of(folded))
            ? folded
            : hts_psl_registrable_domain(folded);
  return reg != NULL && bundle_scope_entry(reg, entry) == NULL;
}

/* Add to b's scope the entry of each host of the comma-separated list hosts,
   skipping a host no scope line can name. */
static void paste_scope_hosts(bundle *b, const char *hosts) {
  while (*hosts != '\0') {
    const size_t len = strcspn(hosts, ",");
    char entry[SCOPE_ENTRY_SIZE];

    if (paste_host_entry(hts_span_at(hosts, len), entry) &&
        bundle_scope_add(b, entry) != NULL)
      return; // the list is full
    hosts += len + (hosts[len] == ',');
  }
}

/* Load the records of text the filter admits into jar. *stored gets how many
   it added. NULL, or why the paste is refused, with its line in *line. */
static const char *paste_load_pass(httrackp *opt, cookie_filter *filter,
                                   const String *text, t_cookie *jar,
                                   int *stored, int *line) {
  text_src src =
      text_src_mem(hts_span_at(StringBuff(*text), StringLength(*text)));
  const int before = paste_jar_count(jar);

  cookie_load_stream(opt, jar, &src, "the paste", filter);
  *stored = paste_jar_count(jar) - before;
  *line = filter->line;
  return filter->why;
}

/* Load the cookies.txt records of text into jar: those of b's scope, then
   those of the hosts list, which may be NULL, while they fit. *left_out gets
   the records of hosts skipped, and with all_hosts those of no scope line,
   because every record is of a host. NULL, or why the paste is refused, with
   its line in *line. */
static const char *paste_load_records(httrackp *opt, bundle *b,
                                      const String *text, t_cookie *jar,
                                      const char *hosts, hts_boolean all_hosts,
                                      int *left_out, int *line) {
  const strlist *const scope = &b->scope;
  const size_t own = TypedArraySize(*scope);
  t_cookie *all = calloct(1, sizeof(t_cookie));
  bundle_jar ctx;
  cookie_filter filter;
  const char *why;
  int stored;

  *left_out = 0;
  *line = 0;
  if (all == NULL)
    return "out of memory";
  all->max_len = sizeof(all->data);
  if (hosts != NULL && paste_scope_round_trips(b))
    paste_scope_hosts(b, hosts);
  memset(&ctx, 0, sizeof(ctx));
  ctx.b = b;
  ctx.all_bundles = all;
  ctx.end_entry = own;
  memset(&filter, 0, sizeof(filter));
  filter.admit = bundle_admit;
  filter.ctx = &ctx;
  why = paste_load_pass(opt, &filter, text, jar, &stored, line);
  // the address's own records first, so the hosts never crowd them out
  if (why == NULL && TypedArraySize(*scope) > own) {
    const size_t max_len = jar->max_len;

    ctx.first_entry = own;
    ctx.end_entry = TypedArraySize(*scope);
    ctx.give_way = HTS_TRUE;
    ctx.admitted = 0;
    ctx.out_of_scope = 0;
    filter.full_skips = HTS_TRUE;
    /* The bundle loads back in file order, so any record can come last, and
       the room a record asks for is not the room it takes. */
    jar->max_len =
        hts_max_size(max_len > COOKIE_HEADROOM ? max_len - COOKIE_HEADROOM : 0,
                     strlen(jar->data) + 1);
    why = paste_load_pass(opt, &filter, text, jar, &stored, line);
    jar->max_len = max_len;
    // admitted records the jar had no room for
    *left_out = ctx.left_out + ctx.admitted - stored;
  }
  // a host the full scope list could not take
  if (why == NULL && all_hosts)
    *left_out += ctx.out_of_scope;
  freet(all);
  return why;
}

/* Append scope lines for b's first keep entries and those covering jar,
   unless all of them are among the first own entries and force is false.
   Returns HTS_FALSE when out of memory. */
static hts_boolean paste_scope_text(const bundle *b, size_t own, size_t keep,
                                    hts_boolean force, const t_cookie *jar,
                                    String *text) {
  char buffer[8192];
  char line[8192];
  char host[COOKIE_MAX_DOMAIN];
  hts_boolean *used;
  hts_boolean any = force || keep > own;
  const char *a = jar->data;
  const strlist *const scope = &b->scope;
  const size_t n = TypedArraySize(*scope);
  size_t i;

  if (n == 0 || (n == own && !force))
    return HTS_TRUE;
  used = calloct(n, sizeof(*used));
  if (used == NULL)
    return HTS_FALSE;
  while (*a != '\0') {
    a += binput(a, HTS_BUF(line));
    if (!cookie_host(cookie_get(HTS_SIZED(buffer), line, 0), HTS_SIZED(host)))
      continue;
    for (i = 0; i < n; i++) {
      if (scope_covers(TypedArrayNth(*scope, i),
                       host[0] == '.' ? host + 1 : host)) {
        used[i] = HTS_TRUE;
        any = any || i >= own;
        break;
      }
    }
  }
  for (i = 0; any && i < n; i++) {
    if (i < keep || used[i]) {
      StringCat(*text, "scope ");
      StringCat(*text, SCOPE_ENTRY_HOST(TypedArrayNth(*scope, i)));
      StringCat(*text, LF);
    }
  }
  freet(used);
  return HTS_TRUE;
}

/* Count the records of jar into *count, and list their domains in hosts,
   ending with ",..." when they do not all fit. */
static void paste_jar_summary(const t_cookie *jar, int *count,
                              char hosts[HTS_PASTE_HOSTS_SIZE]) {
  static const char more[] = ",...";
  char buffer[8192];
  char line[8192];
  const char *a = jar->data;
  hts_boolean cut = HTS_FALSE;

  *count = 0;
  hosts[0] = '\0';
  while (*a != '\0') {
    char needle[COOKIE_MAX_DOMAIN + 2];
    char listed[HTS_PASTE_HOSTS_SIZE + 2];
    const char *dom;

    a += binput(a, HTS_BUF(line));
    dom = cookie_get(HTS_SIZED(buffer), line, 0);
    if (dom[0] == '.')
      dom++;
    if (*count < INT_MAX)
      (*count)++;
    // the list is searched with commas around it, so one domain is one entry
    snprintf(needle, sizeof(needle), ",%s,", dom);
    snprintf(listed, sizeof(listed), ",%s,", hosts);
    if (strstr(listed, needle) != NULL)
      continue;
    if (strlen(dom) + sizeof(more) < HTS_PASTE_HOSTS_SIZE - strlen(hosts)) {
      if (hosts[0] != '\0')
        strlcatbuff(hosts, ",", HTS_PASTE_HOSTS_SIZE);
      strlcatbuff(hosts, dom, HTS_PASTE_HOSTS_SIZE);
    } else {
      cut = HTS_TRUE;
    }
  }
  if (cut)
    strlcatbuff(hosts, hosts[0] != '\0' ? more : more + 1,
                HTS_PASTE_HOSTS_SIZE);
}

/* The size of an hts_paste_result before the dropped field. */
#define PASTE_RESULT_MIN offsetof(hts_paste_result, dropped)

/* Write the reason into result->error. */
static HTS_PRINTF_FUN(2, 3) void paste_fail(hts_paste_result *result,
                                            HTS_FORMAT_STRING const char *fmt,
                                            ...) {
  va_list args;

  va_start(args, fmt);
  // a reason too long for the field is clipped, which is still a reason
  (void) vslprintfbuff(result->error, sizeof(result->error), fmt, args);
  va_end(args);
}

/* Drop the trailing dots of the host of url, in place, so the cookies and the
   start URL name the host the name does. */
static void paste_trim_host_dots(char *url) {
  char *const host = strstr(url, "://") + 3;
  char *const end = host + strcspn(host, ":/?\\");
  char *p = end;

  while (p > host && p[-1] == '.')
    p--;
  memmove(p, end, strlen(end) + 1);
}

/* Rewrite the host of url in its ASCII form, as the engine requests it.
   Returns NULL, or why it has none. */
static const char *paste_host_idna(hts_buf url) {
  char *const host = strstr(url.p, "://") + 3;
  const size_t len = strcspn(host, ":/?\\");
  const char *const rest = host + len;
  char *idna;
  const char *why = NULL;

  if (hts_isStringAscii(hts_span_at(host, len)))
    return NULL;
  idna = hts_convertStringUTF8ToIDNA(hts_span_at(host, len));
  if (idna == NULL ||
      strlen(idna) >= url.size - (size_t) (host - url.p) - strlen(rest))
    why = "the address is too long once its host is in ASCII";
  else {
    hts_lowcase(idna);
    memmove(host + strlen(idna), rest, strlen(rest) + 1);
    memcpy(host, idna, strlen(idna));
  }
  freet(idna);
  return why;
}

/* See htsbundle.h. */
const char *hts_bundle_default_name(const char *url, hts_buf nb) {
  char host[COOKIE_MAX_DOMAIN];
  const char *h = host;
  // "_con.com" is what the escape below makes of con.com
  const char *const taken = "the name is kept for an escaped device name";
  char *const name = nb.p;
  const char *escape;
  hts_boolean www;
  size_t len;

  if (!cookie_url_host(url, HTS_BUF(host)))
    return "the address has no host";
  if (host[0] == '[' || strchr(host, ':') != NULL)
    return "an IP address cannot name a login bundle";
  www = strncmp(host, "www.", 4) == 0;
  for (len = strlen(host); len > 0 && host[len - 1] == '.';)
    host[--len] = '\0';
  // www.github.io is a site of its own, so "www." stays here
  if (hts_registrable_domain(host, name, nb.size) &&
      !hts_host_is_address(hts_span_of(name)) &&
      hts_bundle_name_refusal(name) == NULL)
    return name[0] == '_' && bundle_name_is_device(name + 1) ? taken : NULL;
  if (www)
    h += len < 4 ? len : 4;
  if (*h == '\0')
    return "the address names no site";
  if (*h == '_' && bundle_name_is_device(h + 1))
    return taken;
  escape = bundle_name_is_device(h) ? "_" : "";
  if (!hts_buf_try_cpy(nb, escape) || !hts_buf_try_cat(nb, h))
    return "invalid login bundle name: 128 bytes or more";
  return hts_bundle_name_refusal(name);
}

/* Trim the blanks around the user agent at *ua, into buf. NULL, or why it
   cannot be sent. */
static const char *paste_agent(const char **ua,
                               char buf[HTS_PASTE_AGENT_SIZE]) {
  const char *s = *ua;
  size_t len;

  if (s == NULL || s[0] == '\0') {
    *ua = NULL;
    return NULL;
  }
  s += strspn(s, " \t");
  for (len = strlen(s); len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t');)
    len--;
  if (len == 0)
    return "the user agent is blank";
  if (!hts_buf_put_span(hts_buf_at(buf, HTS_PASTE_AGENT_SIZE),
                        hts_span_at(s, len)) ||
      hts_span_has_control(hts_span_at(s, len), "\t"))
    return "the user agent cannot be used";
  if (paste_has_bidi(hts_span_at(s, len)))
    return "the user agent holds a text direction control";
  *ua = buf;
  return NULL;
}

/* See httrack-library.h. */
HTSEXT_API hts_boolean hts_bundle_from_paste_checked(
    const char *paste, const char *folder, const char *agent, const char *url,
    hts_boolean dry_run, hts_paste_result *result) {
  return hts_bundle_from_paste_flags_checked(
      paste, folder, agent, url, dry_run ? HTS_PASTE_DRY_RUN : 0, result);
}

HTSEXT_API hts_boolean hts_bundle_from_paste(const char *paste,
                                             const char *folder,
                                             const char *agent, const char *url,
                                             hts_boolean dry_run,
                                             hts_paste_result *result) {
  return hts_bundle_from_paste_checked(paste, folder, agent, url, dry_run,
                                       result);
}

/* See httrack-library.h. */
HTSEXT_API hts_boolean hts_bundle_from_paste_flags_checked(
    const char *paste, const char *folder, const char *agent, const char *url,
    unsigned int flags, hts_paste_result *result) {
  return hts_bundle_from_paste_hosts_checked(paste, folder, agent, url, NULL,
                                             flags, result);
}

HTSEXT_API hts_boolean hts_bundle_from_paste_flags(
    const char *paste, const char *folder, const char *agent, const char *url,
    unsigned int flags, hts_paste_result *result) {
  return hts_bundle_from_paste_flags_checked(paste, folder, agent, url, flags,
                                             result);
}

HTSEXT_API hts_boolean hts_bundle_from_paste_hosts(
    const char *paste, const char *folder, const char *agent, const char *url,
    const char *hosts, unsigned int flags, hts_paste_result *result) {
  return hts_bundle_from_paste_hosts_checked(paste, folder, agent, url, hosts,
                                             flags, result);
}

/* The size of an hts_bundle_args with the headers field. */
#define BUNDLE_ARGS_MIN (offsetof(hts_bundle_args, nheaders) + sizeof(size_t))
#define BUNDLE_ARGS_LOGIN                                                      \
  (offsetof(hts_bundle_args, login) + sizeof(const char *))
#define BUNDLE_ARGS_NAME                                                       \
  (offsetof(hts_bundle_args, name) + sizeof(const char *))
#define BUNDLE_ARGS_COOKIES                                                    \
  (offsetof(hts_bundle_args, ncookies) + sizeof(size_t))

/* The HTS_PASTE_* flags the older entry points know. */
#define PASTE_FLAGS_OLD (HTS_PASTE_DRY_RUN | HTS_PASTE_KEEP_EMPTY)

static hts_boolean paste_write(const hts_bundle_args *args, unsigned int known,
                               hts_paste_result *result, String *kept);

/* Why line may not follow the header block headers in a written bundle, or
   NULL. */
static const char *paste_header_refusal(const char *headers, const char *line) {
  const char *why;

  if (line == NULL)
    return "a header line is missing";
  if (hts_span_has_control(hts_span_of(line), "\t"))
    return "a header line holds a control byte";
  if (line[0] == ' ' || line[0] == '\t')
    return "a header line starts with a blank";
  if (strlen(line) >= BUNDLE_LINE_MAX - (sizeof("header ") - 1))
    return "a header line is too long";
  why = http_bundle_written_refusal(line);
  return why != NULL ? why : http_bundle_header_refusal(headers, line);
}

typedef enum merge_read {
  MERGE_READ_OK,
  MERGE_READ_ABSENT,
  MERGE_READ_BAD
} merge_read;

/* Read the bundle file folder/<old->name>.hts up to its cookies into old,
   with its scope. Clears old unless it returns MERGE_READ_OK. */
static merge_read paste_merge_read(httrackp *opt, bundle *old,
                                   const char *folder) {
  char err[512];
  int cookies_line;
  hts_boolean ok;
  text_src src;
  FILE *const fp = bundle_open(opt, old, folder, HTS_BUF(err));

  if (fp == NULL)
    return errno == ENOENT || errno == ENAMETOOLONG ? MERGE_READ_ABSENT
                                                    : MERGE_READ_BAD;
  src = text_src_file(fp);
  ok = bundle_read_head(opt, old, &src, &cookies_line, HTS_BUF(err));
  fclose(fp);
  if (!ok) {
    bundle_clear(old);
    return MERGE_READ_BAD;
  }
  return MERGE_READ_OK;
}

/* Add to b's scope each entry of old's that a scope line gives back, and
   return how many did not fit. */
static int paste_merge_scope(bundle *b, const bundle *old) {
  int lost = 0;
  size_t i;

  for (i = 0; i < TypedArraySize(old->scope); i++) {
    const char *const e = TypedArrayNth(old->scope, i);
    char entry[SCOPE_ENTRY_SIZE];

    if (bundle_scope_entry(SCOPE_ENTRY_HOST(e), entry) == NULL &&
        strcmp(entry, e) == 0 && bundle_scope_add(b, e) != NULL)
      lost++;
  }
  return lost;
}

/* Does jar hold each record line of kept? */
static hts_boolean paste_jar_holds(const char *jar, const char *kept) {
  hts_span rest = hts_span_of(kept), line;

  while (hts_span_next_in(&rest, '\n', &line)) {
    hts_span all = hts_span_of(jar), have;
    hts_boolean found = HTS_FALSE;

    while (!found && hts_span_next_in(&all, '\n', &have))
      found = hts_span_eq(have, line);
    if (!found)
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Does one of the first n entries of outer cover each host an entry of inner
   covers? */
static hts_boolean scope_list_within(const strlist *outer, size_t n,
                                     const strlist *inner) {
  size_t i, j;

  for (i = 0; i < TypedArraySize(*inner); i++) {
    const char *const e = TypedArrayNth(*inner, i);
    hts_boolean covered = HTS_FALSE;

    for (j = 0; j < n && j < TypedArraySize(*outer) && !covered; j++)
      covered = scope_covers(TypedArrayNth(*outer, j), SCOPE_ENTRY_HOST(e));
    if (!covered)
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Append to extra, and to text as header lines, each header line of old whose
   name the new block fresh lacks, while it is allowed and fits. */
static void paste_merge_headers(const bundle *old, const char *fresh,
                                String *extra, String *text) {
  hts_span rest = hts_span_of(StringBuff(old->headers)), line;

  while (hts_span_next_in(&rest, '\n', &line)) {
    char BIGSTK copy[BUNDLE_LINE_MAX];
    char BIGSTK name[BUNDLE_LINE_MAX];

    line = hts_span_trim(line, "", "\r");
    if (!hts_buf_put_span(HTS_BUF(copy), line) ||
        !hts_buf_put_span(
            HTS_BUF(name),
            hts_span_trim(hts_span_at(line.p, hts_span_find(line, ':')), "",
                          " \t")) ||
        http_headers_have_field(fresh, name) ||
        paste_header_refusal(StringBuff(*extra), copy) != NULL ||
        line.len + 2 > BUNDLE_HEADERS_MAX - StringLength(*extra))
      continue;
    StringCat(*extra, copy);
    StringCat(*extra, "\r\n");
    StringCat(*text, "header ");
    StringCat(*text, copy);
    StringCat(*text, LF);
  }
}

/* See httrack-library.h. */
HTSEXT_API hts_boolean hts_bundle_from_paste_hosts_checked(
    const char *paste, const char *folder, const char *agent, const char *url,
    const char *hosts, unsigned int flags, hts_paste_result *result) {
  const hts_bundle_args args = {.size = sizeof(hts_bundle_args),
                                .paste = paste,
                                .folder = folder,
                                .agent = agent,
                                .url = url,
                                .hosts = hosts,
                                .flags = flags};

  return paste_write(&args, PASTE_FLAGS_OLD, result, NULL);
}

/* See httrack-library.h. */
HTSEXT_API hts_boolean hts_bundle_write(const hts_bundle_args *args,
                                        hts_paste_result *result) {
  return paste_write(args, PASTE_FLAGS_OLD | HTS_PASTE_MERGE, result, NULL);
}

/* Copy args into plain, without HTS_PASTE_MERGE and with extra flags. */
static void paste_plain_args(const hts_bundle_args *args, unsigned int extra,
                             hts_bundle_args *plain) {
  const size_t n = args->size < sizeof(*plain) ? args->size : sizeof(*plain);

  memset(plain, 0, sizeof(*plain));
  memcpy(plain, args, n);
  plain->size = n;
  plain->flags = (args->flags & ~HTS_PASTE_MERGE) | extra;
}

/* Why the merged bundle keeping jar would lose a record the plain write of
   args keeps, or NULL. */
static const char *paste_merge_loss(const hts_bundle_args *args,
                                    unsigned int known, const t_cookie *jar) {
  hts_bundle_args plain;
  hts_paste_result *res;
  String kept = STRING_EMPTY;
  const char *why = NULL;

  res = calloct(1, sizeof(*res));
  if (res == NULL)
    return "replaced the old bundle, because memory ran out";
  res->size = sizeof(*res);
  paste_plain_args(args, HTS_PASTE_DRY_RUN, &plain);
  if (paste_write(&plain, known, res, &kept) &&
      !paste_jar_holds(jar->data, StringBuff(kept)))
    why = "replaced the old bundle, because merging it would keep fewer "
          "cookies";
  StringFree(kept);
  freet(res);
  return why;
}

/* Does s hold only the bytes a host name holds? */
static hts_boolean paste_cookie_host(const char *s) {
  static const char host[] = "abcdefghijklmnopqrstuvwxyz"
                             "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._";

  return s[strspn(s, host)] == '\0';
}

/* Copy into site the registrable domain of host, or host itself when it has
   none, even where no scope line can name it. Is host a cookie host? */
static hts_boolean paste_cookie_site(const char *host,
                                     char site[COOKIE_MAX_DOMAIN]) {
  const char *reg;

  if (!cookie_host(host, site, COOKIE_MAX_DOMAIN))
    return HTS_FALSE;
  reg = hts_host_is_address(hts_span_of(site))
            ? NULL
            : hts_psl_registrable_domain(site);
  if (reg != NULL)
    memmove(site, reg, strlen(reg) + 1);
  return HTS_TRUE;
}

/* How the cookie text treats a cookie. */
typedef enum paste_cookie_kind {
  PASTE_COOKIE_DROP, /* the bundle could not keep it */
  PASTE_COOKIE_OWN,  /* of the start URL's site */
  PASTE_COOKIE_OTHER /* of another site */
} paste_cookie_kind;

/* Copy cookie into c and its bare domain, in ASCII, into domain, then classify
   it against own, the start URL's site or NULL. others allows another site. */
static paste_cookie_kind
paste_cookie_classify(const hts_browser_login_cookie *cookie, const char *own,
                      hts_boolean others, hts_browser_login_cookie *c,
                      hts_buf domain) {
  char site[COOKIE_MAX_DOMAIN];
  char entry[SCOPE_ENTRY_SIZE];
  const char *bare;

  memset(c, 0, sizeof(*c));
  memcpy(c, cookie, hts_min_size(cookie->size, sizeof(*c)));
  if (c->path == NULL || c->path[0] == '\0')
    c->path = "/";
  if (c->domain == NULL)
    return PASTE_COOKIE_DROP;
  bare = c->domain[0] == '.' ? c->domain + 1 : c->domain;
  if (!hts_buf_try_cpy(domain, bare))
    return PASTE_COOKIE_DROP;
  // the jar keys an international domain on its ASCII form, as cookie_host does
  if (!hts_isStringAscii(hts_span_of(domain.p))) {
    hts_lowcase(domain.p);
    if (cookie_host_refusal(hts_span_of(domain.p)) != NULL ||
        !hts_host_to_ascii(domain, hts_span_of(domain.p)))
      return PASTE_COOKIE_DROP;
  }
  // the host check keeps a TAB, CR, LF or ',' out of the domain
  if (!paste_cookie_host(domain.p) || domain.p[0] == '.' ||
      hts_span_last(hts_span_of(domain.p)) == '.' || c->expires < -1 ||
      !cookie_usable(c->name, c->value, domain.p, c->path, c->host_only != 0))
    return PASTE_COOKIE_DROP;
  // the loader skips an expired cookie
  if (c->expires >= 0 && c->expires <= (int64_t) time(NULL))
    return PASTE_COOKIE_DROP;
  if (own != NULL && paste_cookie_site(domain.p, site) &&
      strcmp(site, own) == 0)
    return PASTE_COOKIE_OWN;
  // no scope line would let the loader keep it
  if (!others || !paste_host_entry(hts_span_of(domain.p), entry))
    return PASTE_COOKIE_DROP;
  return PASTE_COOKIE_OTHER;
}

/* Append c to text as a cookies.txt record, and domain to the comma-separated
   hosts. Does it fit? */
static hts_boolean paste_cookie_record(const hts_browser_login_cookie *c,
                                       const char *domain, String *text,
                                       String *hosts) {
  String rec = STRING_EMPTY;
  char expires[32];
  hts_boolean ok;

  if (c->http_only)
    StringCat(rec, COOKIE_HTTPONLY_PREFIX);
  // the file form dots a domain cookie, so it loads back the same size
  if (!c->host_only)
    StringCat(rec, ".");
  StringCat(rec, domain);
  StringCat(rec, c->host_only ? "\tFALSE\t" : "\tTRUE\t");
  StringCat(rec, c->path);
  StringCat(rec, c->secure ? "\tTRUE\t" : "\tFALSE\t");
  // -1 is a session cookie, which cookies.txt writes as 0
  snprintf(expires, sizeof(expires), LLintP,
           (LLint) (c->expires == -1 ? 0 : c->expires));
  StringCat(rec, expires);
  StringCat(rec, "\t");
  StringCat(rec, c->name);
  StringCat(rec, "\t");
  StringCat(rec, c->value);
  StringCat(rec, LF);
  // stay below the paste limit
  ok = StringLength(rec) < PASTE_MAX - StringLength(*text);
  if (ok) {
    StringCat(*text, StringBuff(rec));
    if (StringNotEmpty(*hosts))
      StringCat(*hosts, ",");
    StringCat(*hosts, domain);
  }
  StringFree(rec);
  return ok;
}

/* Write the usable cookies among the n as cookies.txt to text, those of url's
   site first, and given_hosts (may be NULL) then each of their domains to
   hosts. *skipped counts the others. Returns NULL, or the reason the call is
   refused. */
static const char *
paste_cookie_text(const hts_browser_login_cookie *const *cookies, size_t n,
                  const char *url, const char *given_hosts, String *text,
                  String *hosts, int *skipped) {
  char host[COOKIE_MAX_DOMAIN];
  char own[COOKIE_MAX_DOMAIN];
  char entry[SCOPE_ENTRY_SIZE];
  const hts_boolean has_own =
      url != NULL && cookie_url_host(hts_typed_url_start(url), HTS_BUF(host)) &&
      paste_cookie_site(host, own);
  // the loader keeps other sites only beside a scope line for the start URL
  const hts_boolean others =
      has_own && paste_host_entry(hts_span_of(host), entry);
  String key = STRING_EMPTY;
  coucal seen;
  size_t i;
  int pass;

  if (cookies == NULL)
    return "no cookies";
  for (i = 0; i < n; i++) {
    if (cookies[i] == NULL)
      return "a cookie is missing";
    if (cookies[i]->size < HTS_BL_COOKIE_SIZE_1)
      return "a cookie is smaller than its first version";
  }
  seen = coucal_new(0);
  if (seen == NULL)
    return "out of memory";
  if (given_hosts != NULL)
    StringCat(*hosts, given_hosts);
  // the start URL's cookies first, so the paste limit never crowds them out
  for (pass = 0; pass < 2; pass++) {
    const hts_boolean own_pass = pass == 0;

    for (i = 0; i < n; i++) {
      hts_browser_login_cookie c;
      char domain[COOKIE_MAX_DOMAIN];
      const paste_cookie_kind kind = paste_cookie_classify(
          cookies[i], has_own ? own : NULL, others, &c, HTS_BUF(domain));

      if (kind == PASTE_COOKIE_DROP) {
        if (pass == 0)
          (*skipped)++;
      } else if ((kind == PASTE_COOKIE_OWN) == own_pass) {
        // the jar's key, as cookie_is_self in htsbauth.c compares it
        StringCopy(key, domain);
        hts_lowcase(StringBuffRW(key));
        StringCat(key, "\t");
        StringCat(key, c.name);
        StringCat(key, "\t");
        StringCat(key, c.path);
        if (coucal_exists(seen, StringBuff(key)) ||
            !paste_cookie_record(&c, domain, text, hosts))
          (*skipped)++;
        else
          coucal_write(seen, StringBuff(key), 0);
      }
    }
  }
  StringFree(key);
  coucal_delete(&seen);
  return NULL;
}

/* hts_bundle_write(), refusing a flag outside known. kept, when not NULL,
   receives a copy of the cookie records written. */
static hts_boolean paste_write(const hts_bundle_args *args, unsigned int known,
                               hts_paste_result *result, String *kept) {
  const char *paste, *folder, *agent, *url, *hosts, *given;
  unsigned int flags;
  hts_boolean dry_run, keep_empty, merged = HTS_FALSE, carried = HTS_FALSE;
  const char *unmerged = NULL;
  String extra = STRING_EMPTY;
  String fresh = STRING_EMPTY;
  paste_curl c;
  String records = STRING_EMPTY;
  String text = STRING_EMPTY;
  String cookie_text = STRING_EMPTY;
  String cookie_hosts = STRING_EMPTY;
  bundle b, check, old;
  t_cookie *jar = NULL, *all = NULL;
  httrackp *opt = NULL;
  char name[HTS_BUNDLE_NAME_MAX];
  char base[HTS_URLMAXSIZE];
  char path[HTS_URLMAXSIZE * 2];
  char ua_buf[HTS_PASTE_AGENT_SIZE];
  char login[HTS_URLMAXSIZE];
  char err[512];
  const char *ua;
  const char *why;
  text_src src;
  hts_boolean curl, ok = HTS_TRUE;
  int count = 0, dropped = 0, skipped = 0, lost = 0, line;
  size_t len, i, own = 0, keep = 0, size = 0, clear, ncookies;

  memset(&c, 0, sizeof(c));
  memset(&b, 0, sizeof(b));
  memset(&check, 0, sizeof(check));
  memset(&old, 0, sizeof(old));
  StringInit(c.cookies);
  if (args == NULL || args->size < BUNDLE_ARGS_MIN || result == NULL ||
      result->size < PASTE_RESULT_MIN)
    return HTS_FALSE;
  paste = args->paste;
  folder = args->folder;
  agent = args->agent;
  url = args->url;
  hosts = args->hosts;
  flags = args->flags;
  given = args->size >= BUNDLE_ARGS_NAME ? args->name : NULL;
  ncookies = args->size >= BUNDLE_ARGS_COOKIES ? args->ncookies : 0;
  dry_run = (flags & HTS_PASTE_DRY_RUN) != 0;
  keep_empty = (flags & HTS_PASTE_KEEP_EMPTY) != 0;
  size = result->size;
  clear = size < sizeof(*result) ? size : sizeof(*result);
  memset(result, 0, clear);
  result->size = size;

  if ((flags & ~known) != 0) {
    paste_fail(result, "unknown flags 0x%x", flags);
    goto fail;
  }
  if (ncookies != 0) {
    if (paste != NULL) {
      paste_fail(result, "pass a paste or cookies, not both");
      goto fail;
    }
    why = paste_cookie_text(args->cookies, ncookies, url, hosts, &cookie_text,
                            &cookie_hosts, &skipped);
    if (why == NULL && StringLength(cookie_text) == 0 && !keep_empty)
      why = "no cookie can go into a bundle";
    if (why != NULL) {
      paste_fail(result, "%s", why);
      goto fail;
    }
    paste = StringBuff(cookie_text);
    hosts = StringBuff(cookie_hosts);
  }
  if (paste == NULL && keep_empty)
    paste = "";
  // validate the paste before reading it, so a stray byte never reaches a file
  if (paste == NULL ||
      (paste[strspn(paste, HTS_BLANKS)] == '\0' && !keep_empty)) {
    paste_fail(result, "nothing was pasted");
    goto fail;
  }
  len = strlen(paste);
  if (len >= PASTE_MAX) {
    paste_fail(result, "the paste is longer than %d bytes", PASTE_MAX - 1);
    goto fail;
  }
  if (hts_span_has_control(hts_span_at(paste, len), "\t\n\r")) {
    paste_fail(result, "the paste holds a control byte");
    goto fail;
  }
  if (!dry_run && (folder == NULL || folder[0] == '\0')) {
    paste_fail(result, "no project folder to write the bundle to");
    goto fail;
  }
  if (strncmp(paste, "\xEF\xBB\xBF", 3) == 0)
    paste += 3;

  // cookie text is never a cURL command, whatever a cookie domain says
  curl = ncookies == 0 && paste_is_curl(paste);
  if (curl) {
    why = curl_split(paste, &c);
    if (why == NULL)
      why = curl_options(&c);
    if (why != NULL) {
      paste_fail(result, "%s", why);
      goto fail;
    }
    url = c.url;
  } else if (url == NULL || url[0] == '\0') {
    paste_fail(result, "a cookies.txt needs the address of the site");
    goto fail;
  }
  ua = curl && c.ua != NULL && c.ua[0] != '\0' ? c.ua : agent;
  why = paste_agent(&ua, ua_buf);
  if (why != NULL) {
    paste_fail(result, "%s", why);
    goto fail;
  }

  // the fragment is cut, because a sign-in can return a token there
  len = strcspn(url, "#");
  if (!hts_starts_with_ci(url, "http://") &&
      !hts_starts_with_ci(url, "https://")) {
    paste_fail(result, "the address is not an http or https URL");
    goto fail;
  }
  if (!hts_buf_put_span(HTS_BUF(base), hts_span_at(url, len)) ||
      hts_span_has_control(hts_span_at(url, len), "\t")) {
    paste_fail(result, "the address cannot be used");
    goto fail;
  }
  if (paste_has_bidi(hts_span_at(url, len))) {
    paste_fail(result, "the address holds a text direction control");
    goto fail;
  }
  {
    const char *const auth = strstr(base, "://") + 3;

    // the password would land in the URL list and the project file, and a
    // typed URL's login runs up to the first '/'
    if (memchr(auth, '@', strcspn(auth, "/")) != NULL) {
      paste_fail(result, "the address holds a user name or password");
      goto fail;
    }
    why = cookie_host_refusal(hts_span_at(auth, strcspn(auth, ":/?\\")));
    if (why != NULL) {
      paste_fail(result, "%s", why);
      goto fail;
    }
  }
  if (given != NULL) {
    why = hts_bundle_name_refusal(given);
    if (why == NULL)
      strcpybuff(name, given);
  } else {
    why = hts_bundle_default_name(base, HTS_BUF(name));
  }
  if (why != NULL) {
    paste_fail(result, "%s", why);
    goto fail;
  }
  paste_trim_host_dots(base);
  why = paste_host_idna(HTS_BUF(base));
  if (why != NULL) {
    paste_fail(result, "%s", why);
    goto fail;
  }
  if (strlen(name) + strlen(HTS_BUNDLE_SUFFIX) >=
      HTS_CDLMAXSIZE - strlen(base)) {
    paste_fail(
        result,
        "the address is longer than %d bytes once the bundle name is added",
        HTS_CDLMAXSIZE - 1);
    goto fail;
  }

  login[0] = '\0';
  if (args->size >= BUNDLE_ARGS_LOGIN && args->login != NULL) {
    why = paste_has_bidi(hts_span_of(args->login))
              ? "the login page holds a text direction control"
              : bundle_login_url(args->login, HTS_BUF(login));
    if (why != NULL) {
      paste_fail(result, "%s", why);
      goto fail;
    }
  }
  if (args->nheaders != 0 && args->headers == NULL) {
    paste_fail(result, "no header lines");
    goto fail;
  }
  if (c.auth != NULL) {
    StringCat(extra, c.auth);
    StringCat(extra, "\r\n");
  }
  for (i = 0; i < args->nheaders; i++) {
    why = paste_header_refusal(StringBuff(extra), args->headers[i]);
    if (why == NULL &&
        strlen(args->headers[i]) + 2 > BUNDLE_HEADERS_MAX - StringLength(extra))
      why = "the header lines are too long";
    if (why != NULL) {
      paste_fail(result, "header line %d: %s", (int) i + 1, why);
      goto fail;
    }
    StringCat(extra, args->headers[i]);
    StringCat(extra, "\r\n");
  }
  opt = hts_create_opt();
  jar = calloct(1, sizeof(t_cookie));
  all = calloct(1, sizeof(t_cookie));
  if (opt == NULL || jar == NULL || all == NULL ||
      !paste_bundle(&b, name, base) || !paste_bundle(&check, name, base)) {
    paste_fail(result, "out of memory");
    goto fail;
  }
  opt->log = NULL; // the reason goes to the caller, not to stdout
  jar->max_len = COOKIE_MAX_JAR;
  all->max_len = sizeof(all->data);
  // a file that cannot be read is replaced as without the flag
  if ((flags & HTS_PASTE_MERGE) != 0 && folder != NULL && folder[0] != '\0') {
    if (!paste_bundle(&old, name, base)) {
      paste_fail(result, "out of memory");
      goto fail;
    }
    switch (paste_merge_read(opt, &old, folder)) {
    case MERGE_READ_OK:
      merged = HTS_TRUE;
      break;
    case MERGE_READ_ABSENT:
      break;
    case MERGE_READ_BAD: // the GUI shows only the note, so say what was lost
      unmerged = "replaced the old bundle, because it could not be read";
      goto done;
    }
  }

  // the cookies, into jar
  if (curl) {
    why = paste_curl_cookies(opt, jar, &c, base);
    if (why != NULL) {
      paste_fail(result, "%s", why);
      goto fail;
    }
    if (merged) { // its own scope, written beside the old file's
      (void) bundle_note_url(&b, base);
      own = TypedArraySize(b.scope);
      lost = paste_merge_scope(&b, &old);
      keep = TypedArraySize(b.scope);
    }
  } else {
    paste_records(paste, &records);
    why = bundle_note_url(&b, base);
    if (why != NULL) {
      paste_fail(result, "%s", why);
      goto fail;
    }
    own = TypedArraySize(b.scope);
    if (merged)
      lost = paste_merge_scope(&b, &old);
    keep = TypedArraySize(b.scope);
    why = paste_load_records(opt, &b, &records, jar, hosts, ncookies != 0,
                             &dropped, &line);
    if (why != NULL) {
      paste_fail(result, "line %d of the paste: %s", line, why);
      goto fail;
    }
  }

  // no scope line names a single-label host, so the old url lines would carry
  // the scope of the whole file
  if (merged &&
      (!paste_scope_round_trips(&b) || !paste_scope_round_trips(&old))) {
    unmerged = "replaced the old bundle, because its scope cannot be written "
               "as scope lines";
    goto done; // falls back to the plain write
  }
  StringCat(text, "# HTTrack bundle 1" LF);
  if (ua != NULL) {
    StringCat(text, "ua ");
    StringCat(text, ua);
    StringCat(text, LF);
  }
  if (login[0] == '\0' && merged && old.login != NULL)
    (void) hts_buf_cpy_clip(HTS_BUF(login), old.login);
  if (login[0] != '\0') {
    StringCat(text, "login ");
    StringCat(text, login);
    StringCat(text, LF);
  }
  if (c.auth != NULL) {
    StringCat(text, "header ");
    StringCat(text, c.auth);
    StringCat(text, LF);
  }
  for (i = 0; i < args->nheaders; i++) {
    StringCat(text, "header ");
    StringCat(text, args->headers[i]);
    StringCat(text, LF);
  }
  if (merged) {
    StringCopyS(fresh, extra);
    paste_merge_headers(&old, StringBuff(fresh), &extra, &text);
    carried = StringLength(extra) > StringLength(fresh);
    for (i = 0; i < TypedArraySize(old.urls); i++) {
      StringCat(text, "url ");
      StringCat(text, TypedArrayNth(old.urls, i));
      StringCat(text, LF);
    }
  }
  // old scope lines stay, or the url lines and start URLs would widen them
  if (!paste_scope_text(&b, own, keep, merged && old.scope_given, jar, &text)) {
    paste_fail(result, "out of memory");
    goto fail;
  }
  if (!keep_empty || jar->data[0] != '\0') {
    StringCat(text, "cookies" LF);
    cookie_records_text(jar, &text);
  }

  // read it back through the engine's own loader, which also gives the count
  memset(jar->data, 0, sizeof(jar->data));
  opt->cookie = jar;
  src = text_src_mem(hts_span_at(StringBuff(text), StringLength(text)));
  if (!bundle_load_src(opt, &check, &src, NULL, all, NULL, NULL, NULL,
                       HTS_BUF(err))) {
    paste_fail(result, "%s", err);
    goto fail;
  }
  if (merged) {
    // without scope lines, a start URL naming the bundle widens its scope
    if (carried && !(old.scope_given &&
                     scope_list_within(&old.scope, TypedArraySize(old.scope),
                                       &check.scope)))
      unmerged = "replaced the old bundle, because merging it would send its "
                 "header lines to a new host";
    else if (StringNotEmpty(fresh) &&
             !scope_list_within(&b.scope, own, &check.scope))
      unmerged = "replaced the old bundle, because merging it would send the "
                 "new header lines to the old file's hosts";
    else
      unmerged = paste_merge_loss(args, known, jar);
    if (unmerged != NULL)
      goto done; // falls back to the plain write
  }
  if (kept != NULL)
    StringCopy(*kept, jar->data);
  paste_jar_summary(jar, &count, result->hosts);
  if (count == 0 && c.auth == NULL && !keep_empty) {
    paste_fail(result, "the paste holds no cookie for %s", name);
    goto fail;
  }

  if (!dry_run) {
    if (!bundle_path(HTS_BUF(path), folder, name)) {
      paste_fail(result, "the folder path is too long");
      goto fail;
    }
    if (!cookie_write_replace(
            path, hts_span_at(StringBuff(text), StringLength(text)))) {
      paste_fail(result, "cannot write %s: %s", path, strerror(errno));
      goto fail;
    }
  }
  strcpybuff(result->name, name);
  slprintfbuff_clip(result->url, sizeof(result->url), "%s%s%s", base,
                    HTS_BUNDLE_SUFFIX, name);
  if (ua != NULL)
    strcpybuff(result->agent, ua);
  result->cookies = count;
  if (size >= PASTE_RESULT_MIN + sizeof(result->dropped))
    result->dropped = dropped + skipped;
  if (size >= offsetof(hts_paste_result, lost) + sizeof(result->lost))
    result->lost = lost;

  goto done;

fail:
  ok = HTS_FALSE;
done:
  if (!ok) {
    char reason[sizeof(result->error)];

    strcpybuff(reason, result->error);
    memset(result, 0, clear);
    result->size = size;
    strcpybuff(result->error, reason);
  }
  if (opt != NULL) {
    opt->cookie = NULL;
    hts_free_opt(opt);
  }
  freet(jar);
  freet(all);
  paste_bundle_free(&b);
  paste_bundle_free(&check);
  paste_bundle_free(&old);
  strlist_free(&c.words);
  StringFree(c.cookies);
  StringFree(records);
  StringFree(text);
  StringFree(cookie_text);
  StringFree(cookie_hosts);
  StringFree(extra);
  StringFree(fresh);
  if (unmerged != NULL) {
    hts_bundle_args plain;

    paste_plain_args(args, 0, &plain);
    ok = paste_write(&plain, known, result, kept);
    if (ok && size >= offsetof(hts_paste_result, note) + sizeof(result->note))
      strcpybuff(result->note, unmerged);
  }
  return ok;
}
