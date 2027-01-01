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
/*       basic authentication: password storage                 */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsbauth.h"

#include <limits.h>
#include <stdarg.h>
#include <stdint.h>

/* specific definitions */
#include "htsglobal.h"
#include "htslib.h"
#include "htslines.h"
#include "htscore.h"
#include "htspsl.h"
#include "htsbundle.h"
#include "htsdate.h"
#include "htsio.h"
#include "htscookie_selftest.h"
#include "htscookiefile.h"
#include "htscharset.h"
#ifdef _WIN32
#include <io.h> /* _commit */
#endif

/* END specific definitions */

/* A jar record marks it in field 7. The fields are 0 domain, 1 subdomains,
   2 path, 3 secure, 4 expiry, 5 name, 6 value and 7 HttpOnly. */
#define COOKIE_HTTPONLY_FIELD "HttpOnly"

/* Is uc a capital letter of the Latin, Greek, Cyrillic or Armenian script? */
static hts_boolean cookie_is_capital(hts_UCS4 uc) {
  if (uc >= 0x100 && uc <= 0x17f) // Latin Extended-A pairs capital first
    return uc == 0x178 ||
           ((uc <= 0x137 || (uc >= 0x14a && uc <= 0x177)) && uc % 2 == 0) ||
           (((uc >= 0x139 && uc <= 0x148) || (uc >= 0x179 && uc <= 0x17e)) &&
            uc % 2 == 1);
  if ((uc >= 0x460 && uc <= 0x481) || (uc >= 0x48a && uc <= 0x4bf) ||
      (uc >= 0x4d0 && uc <= 0x52f) || (uc >= 0x1e00 && uc <= 0x1e95) ||
      (uc >= 0x1ea0 && uc <= 0x1eff))
    return uc % 2 == 0;
  if (uc >= 0x4c1 && uc <= 0x4ce)
    return uc % 2 == 1;
  if (uc >= 0x3d8 && uc <= 0x3ef) // Greek archaic letters and Coptic
    return uc % 2 == 0;
  return (uc >= 0xc0 && uc <= 0xde && uc != 0xd7) || uc == 0x370 ||
         uc == 0x372 || uc == 0x376 || uc == 0x37f || uc == 0x386 ||
         (uc >= 0x388 && uc <= 0x38a) || uc == 0x38c || uc == 0x38e ||
         uc == 0x38f || (uc >= 0x391 && uc <= 0x3ab && uc != 0x3a2) ||
         uc == 0x3cf || (uc >= 0x3d2 && uc <= 0x3d4) || uc == 0x3f4 ||
         uc == 0x3f7 || uc == 0x3f9 || uc == 0x3fa ||
         (uc >= 0x3fd && uc <= 0x3ff) || (uc >= 0x400 && uc <= 0x42f) ||
         uc == 0x4c0 || (uc >= 0x531 && uc <= 0x556) || uc == 0x1e9e ||
         (uc >= 0xff21 && uc <= 0xff3a);
}

/* See htsbundle.h. */
const char *cookie_host_refusal(hts_span host) {
  size_t i, n;
  hts_UCS4 uc;

  if (!hts_isStringUTF8(host))
    return "the host is not valid UTF-8";
  for (i = 0; i < host.len; i += n) {
    n = hts_readUTF8(hts_span_skip(host, i), &uc);
    if (n == 0) // a stalled reader would loop forever
      return "the host is not valid UTF-8";
    if (cookie_is_capital(uc))
      return "write the host in lowercase";
  }
  return NULL;
}

/* See htsbauth.h. */
hts_boolean cookie_host(const char *adr, char *dst, size_t dst_size) {
  const char *host = jump_identification_const(adr);
  hts_boolean literal = HTS_FALSE;
  size_t len;

  if (host[0] == '[') { // bracketed IPv6 literal, [::1]:8080
    const char *const end = strchr(host, ']');

    // only an IPv6 literal and a port, or "[a.test].b" gets a.test cookies
    const size_t addr_len = end != NULL ? strcspn(host + 1, "%]") : 0;

    if (end == NULL || (end[1] != '\0' && end[1] != ':') ||
        memchr(host, ':', (size_t) (end - host)) == NULL ||
        strspn(host + 1, "0123456789abcdefABCDEF:.") != addr_len)
      return HTS_FALSE;
    literal = HTS_TRUE;
    host++;
    len = (size_t) (end - host);
  } else {
    const char *port = strchr(host, ':');

    // several colons means a bare IPv6 literal, which has no port to cut
    if (port != NULL && strchr(port + 1, ':') != NULL)
      port = NULL;
    len = port != NULL ? (size_t) (port - host) : strlen(host);
  }
  // an empty domain is a suffix of every host, so it would match all of them
  if (len == 0 ||
      !hts_buf_put_span(hts_buf_at(dst, dst_size), hts_span_at(host, len)))
    return HTS_FALSE;
  // host names are case-insensitive, so one folded spelling reaches one entry
  hts_lowcase(dst);
  // a request names an international host in ASCII, so the jar keys on ASCII
  if (!hts_isStringAscii(hts_span_of(dst)) &&
      cookie_host_refusal(hts_span_of(dst)) != NULL)
    return HTS_FALSE;
  if (!hts_host_to_ascii(hts_buf_at(dst, dst_size), hts_span_of(dst)))
    return HTS_FALSE;
  /* "%25" is RFC 6874's URI spelling of a zone id's '%'. Only a bracketed
     literal carries it, because a bare host's '%' is already literal. */
  if (literal) {
    char *const zone = strchr(dst, '%');

    if (zone != NULL && zone[1] == '2' && zone[2] == '5')
      memmove(zone + 1, zone + 3, strlen(zone + 3) + 1);
  }
  return HTS_TRUE;
}

static hts_boolean cookie_domain_is_suffix(const char *domain);
static hts_boolean cookie_fits(t_cookie *cookie, const char *domain,
                               const char *cook_name, const char *path,
                               size_t need);
static hts_boolean cookie_make_room(t_cookie *cookie, const char *domain,
                                    const char *cook_name, const char *path,
                                    size_t need, t_cookie *keep,
                                    size_t *evicted);
static hts_boolean cookie_over_share(size_t count, size_t bytes);

/* Write domain into host as cookie_host does, and say whether a jar can
   store the record's fields. */
static hts_boolean cookie_fields_check(const char *cook_name,
                                       const char *cook_value,
                                       const char *domain, const char *path,
                                       hts_buf host) {
  /* One representation per host, because an old or hand-edited jar carries a
     port the send side no longer queries with. */
  if (!cookie_host(domain, host.p, host.size))
    return HTS_FALSE;
  // a TAB or a line break inside a field would forge another field or record
  if (strpbrk(cook_name, "\t\r\n") != NULL ||
      strpbrk(cook_value, "\t\r\n") != NULL ||
      strpbrk(host.p, "\t\r\n") != NULL || strpbrk(path, "\t\r\n") != NULL)
    return HTS_FALSE;
  /* RFC 6265 6.1 asks for 4096 bytes of name and value per cookie. The first
     test keeps the subtraction in the second from wrapping. */
  return strlen(cook_name) <= COOKIE_MAX_PAIR &&
         strlen(cook_value) <= COOKIE_MAX_PAIR - strlen(cook_name) &&
         strlen(path) <= COOKIE_MAX_PATH;
}

/* See htsbauth.h. */
hts_boolean cookie_fields_ok(const char *cook_name, const char *cook_value,
                             const char *domain, const char *path) {
  char host[COOKIE_MAX_DOMAIN];

  return cookie_fields_check(cook_name, cook_value, domain, path,
                             HTS_BUF(host));
}

/* The room a record takes in the jar's accounting. The lengths are bounded
   by cookie_fields_check, so the sum cannot wrap. */
static size_t cookie_need(const char *cook_name, const char *cook_value,
                          const char *domain, const char *path) {
  return strlen(cook_value) + strlen(cook_name) + strlen(domain) +
         strlen(path) + COOKIE_HEADROOM;
}

/* See htsbauth.h. Records are kept longest path first. reloaded marks a
   record that a jar file gives back, and exempts it from COOKIE_HEADROOM. */
static int cookie_set_impl(t_cookie *cookie, const char *cook_name,
                           const char *cook_value, const char *domain,
                           const char *path, const cookie_attr *attr,
                           hts_boolean cap_host, t_cookie *keep,
                           size_t *evicted, hts_boolean reloaded) {
  static const cookie_attr session = {.host_only = HTS_FALSE,
                                      .secure = HTS_FALSE,
                                      .http_only = HTS_FALSE,
                                      .expires = 0};
  char host[COOKIE_MAX_DOMAIN];
  char *a = cookie->data;
  char *insert;
  char *old;
  size_t used;
  size_t need;
  char cook[16384];
  hts_boolean host_only;

  if (attr == NULL)
    attr = &session;
  if (!cookie_fields_check(cook_name, cook_value, domain, path, HTS_BUF(host)))
    return -1;

  domain = host;
  // a public suffix such as "com" reaches only that host (RFC 6265 5.3 step 5)
  host_only = attr->host_only || cookie_domain_is_suffix(domain);
  /* The record this one replaces still holds its room, so count it free, but
     remove it only once the new one is known to fit. */
  need = cookie_need(cook_name, cook_value, domain, path);
  if (cap_host && !cookie_fits(cookie, domain, cook_name, path, need))
    (void) cookie_make_room(cookie, domain, cook_name, path, need, keep,
                            evicted);
  old = cookie_find_exact(cookie->data, cook_name, domain, path);
  used = strlen(cookie->data) -
         (old != NULL ? (size_t) (cookie_nextfield(old) - old) : 0);
  // a saved jar meets only the exact-length test below, so it fits on reload
  if (!reloaded && (need > cookie->max_len || used > cookie->max_len - need))
    return -1; // no room to add it
  /* The Netscape fields, then an eighth only this jar reads, because the file
     form marks HttpOnly with a "#HttpOnly_" prefix instead (see cookie_save).
     A domain cookie takes the leading dot the file gives it, so a reload
     does not grow it.
     The checks above bound the record far below sizeof(cook). */
  (void) snprintf(
      cook, sizeof(cook), "%s%s\t%s\t%s\t%s\t" LLintP "\t%s\t%s%s\n",
      host_only || domain[0] == '.' ? "" : ".", domain,
      host_only ? "FALSE" : "TRUE", path, attr->secure ? "TRUE" : "FALSE",
      (LLint) attr->expires, cook_name, cook_value,
      attr->http_only ? "\t" COOKIE_HTTPONLY_FIELD : "");
  /* fires only if the record outgrows COOKIE_HEADROOM, or was given none */
  if (used >= cookie->max_len || strlen(cook) >= cookie->max_len - used)
    return -1; // no room to add it
  if (old != NULL)
    cookie_delete(old, cookie->max_len - (size_t) (old - cookie->data),
                  (size_t) (cookie_nextfield(old) - old));

  insert = a; // the longest path goes first, so insert before shorter ones
  while (*a) {
    if (cookie_field(a, 2).len < strlen(path))
      a = cookie->data + strlen(cookie->data);
    else {
      a = cookie_nextfield(a);
      insert = a;
    }
  }
  cookie_insert(insert, cookie->max_len - (size_t) (insert - cookie->data),
                cook);
  return 0;
}

/* See htsbauth.h. */
int cookie_set(t_cookie *cookie, const char *cook_name, const char *cook_value,
               const char *domain, const char *path, const cookie_attr *attr) {
  return cookie_set_impl(cookie, cook_name, cook_value, domain, path, attr,
                         HTS_FALSE, NULL, NULL, HTS_FALSE);
}

/* See htsbauth.h. */
int cookie_set_capped(t_cookie *cookie, const char *cook_name,
                      const char *cook_value, const char *domain,
                      const char *path, const cookie_attr *attr) {
  return cookie_set_impl(cookie, cook_name, cook_value, domain, path, attr,
                         HTS_TRUE, NULL, NULL, HTS_FALSE);
}

/* See htsbauth.h. */
int cookie_add(t_cookie *cookie, const char *cook_name, const char *cook_value,
               const char *domain, const char *path) {
  return cookie_set(cookie, cook_name, cook_value, domain, path, NULL);
}

/* Is the record at rec host-only? Field 1 is the Netscape include-subdomains
   flag, and only TRUE, in any case, widens the cookie, as in curl. */
hts_boolean cookie_is_host_only(const char *rec) {
  return !hts_span_eq_ci(cookie_field(rec, 1), hts_span_of("TRUE"));
}

/* Is the record at rec Secure? Field 3 is the flag, and only FALSE, in any
   case, lets the cookie go out over http. */
static hts_boolean cookie_is_secure(const char *rec) {
  return !hts_span_eq_ci(cookie_field(rec, 3), hts_span_of("FALSE"));
}

/* D without one leading dot, the Netscape spelling of the same domain. */
static hts_span cookie_bare(hts_span d) {
  return hts_span_starts_with(d, hts_span_of(".")) ? hts_span_skip(d, 1) : d;
}

/* Do two jar domains name the same domain? */
static hts_boolean cookie_same_domain(hts_span a, const char *b) {
  return hts_span_eq_ci(cookie_bare(a), cookie_bare(hts_span_of(b)));
}

/* Has keep a record with rec's name, domain and path? */
static hts_boolean cookie_key_in(t_cookie *keep, const char *rec) {
  const hts_span name = cookie_field(rec, 5);
  const hts_span dom = cookie_bare(cookie_field(rec, 0));
  const hts_span path = cookie_field(rec, 2);
  char *k;

  for (k = keep->data; *k != '\0'; k = cookie_nextfield(k)) {
    if (hts_span_eq(cookie_field(k, 5), name) &&
        hts_span_eq(cookie_field(k, 2), path) &&
        hts_span_eq_ci(cookie_bare(cookie_field(k, 0)), dom))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* See htsbundle.h. */
hts_boolean cookie_set_making_room(t_cookie *cookie, const char *cook_name,
                                   const char *cook_value, const char *domain,
                                   const char *path, const cookie_attr *attr,
                                   t_cookie *keep, size_t *evicted) {
  return cookie_set_impl(cookie, cook_name, cook_value, domain, path, attr,
                         HTS_TRUE, keep, evicted, HTS_FALSE) == 0;
}

/* A host may hold this many records, or this many bytes of them (a quarter of
   the jar), before a full jar evicts its records. 50 is RFC 6265 6.1's minimum.
 */
#define COOKIE_HOST_MAX_COUNT 50
#define COOKIE_HOST_MAX_BYTES 8192

/* Does a record needing `need` bytes fit in the jar? The record it replaces is
   counted free. */
static hts_boolean cookie_fits(t_cookie *cookie, const char *domain,
                               const char *cook_name, const char *path,
                               size_t need) {
  char *const old = cookie_find_exact(cookie->data, cook_name, domain, path);
  const size_t used =
      strlen(cookie->data) -
      (old != NULL ? (size_t) (cookie_nextfield(old) - old) : 0);

  return need <= cookie->max_len && used <= cookie->max_len - need;
}

/* Is a host with this many records and bytes over its share? */
static hts_boolean cookie_over_share(size_t count, size_t bytes) {
  return count > COOKIE_HOST_MAX_COUNT || bytes > COOKIE_HOST_MAX_BYTES
             ? HTS_TRUE
             : HTS_FALSE;
}

/* A record of the jar, as the eviction plan sees it. */
typedef struct cookie_rec {
  char *p;
  size_t len;
  size_t plen; // path length, the age rank
  size_t pos;  // place in the jar, the tie-break
  size_t host;
  hts_boolean secure; // goes after the host's other records (RFC 6265bis 5.7)
  hts_boolean kept;   // keep names it, so it stays
} cookie_rec;

/* One host: its tally, and its records in eviction order. */
typedef struct cookie_host_tally {
  char *dom;
  size_t count;
  size_t bytes;
  size_t cur; // next victim in the sorted records
  size_t end;
} cookie_host_tally;

/* Is the record at a the one cookie_set replaces? */
static hts_boolean cookie_is_self(const char *a, hts_span name,
                                  const char *domain, hts_span path) {
  return hts_span_eq(cookie_field(a, 5), name) &&
         cookie_same_domain(cookie_field(a, 0), domain) &&
         hts_span_eq(cookie_field(a, 2), path);
}

/* Hash of a domain as cookie_same_domain sees it. */
static size_t cookie_domain_hash(hts_span d) {
  const hts_span bare = cookie_bare(d);
  size_t h = 5381;
  size_t i;

  for (i = 0; i < bare.len; i++)
    h = h * 33 + (size_t) hichar((unsigned char) bare.p[i]);
  return h;
}

/* Oldest first within a host: the shortest path, then the earliest place. */
static int cookie_rec_cmp(const void *x, const void *y) {
  const cookie_rec *a = x, *b = y;

  if (a->host != b->host)
    return a->host < b->host ? -1 : 1;
  if (a->secure != b->secure)
    return a->secure ? 1 : -1;
  if (a->plen != b->plen)
    return a->plen < b->plen ? -1 : 1;
  return a->pos < b->pos ? -1 : a->pos > b->pos ? 1 : 0;
}

/* Evict the oldest records of the largest host over its share until `need`
   bytes fit. The jar keeps no age, so the oldest is the shortest path's first
   record. The setter's host counts the new record, and the replaced record
   stays, as do the records keep (if not NULL) has a key of. The jar is
   untouched unless the record then fits. Adds the count evicted to *evicted
   (if not NULL). */
static hts_boolean cookie_make_room(t_cookie *cookie, const char *domain,
                                    const char *cook_name, const char *path,
                                    size_t need, t_cookie *keep,
                                    size_t *evicted) {
  char *const data = cookie->data;
  const size_t max_len = cookie->max_len;
  const size_t rec_len = need - COOKIE_HEADROOM;
  const size_t total = strlen(data);
  size_t n = 0, nh = 1, used, self_len = 0, freeable = 0, mask, i, k;
  size_t self_pos = (size_t) -1;
  cookie_rec *recs = NULL;
  cookie_host_tally *hosts = NULL;
  size_t *table = NULL, *over = NULL;
  unsigned char *evict = NULL;
  char *pool = NULL, *pool_end;
  size_t nover = 0, gone = 0;
  hts_boolean ok = HTS_FALSE;
  char *a, *dst;

  if (need > max_len)
    return HTS_FALSE;
  for (a = data; *a != '\0'; a = cookie_nextfield(a))
    n++;
  for (mask = 1; mask < 2 * (n + 1); mask <<= 1)
    ;
  recs = calloct(n + 1, sizeof(*recs));
  hosts = calloct(n + 1, sizeof(*hosts));
  table = calloct(mask, sizeof(*table)); // host index + 1, 0 for empty
  over = calloct(n + 1, sizeof(*over));
  evict = calloct(n + 1, 1);
  pool = calloct(total + strlen(domain) + n + 2, 1);
  if (recs == NULL || hosts == NULL || table == NULL || over == NULL ||
      evict == NULL || pool == NULL)
    goto done;
  pool_end = pool;
  /* Host 0 is the setter's, holding the new record. */
  memcpy(pool_end, domain, strlen(domain) + 1);
  hosts[0].dom = pool_end;
  hosts[0].count = 1;
  hosts[0].bytes = rec_len;
  pool_end += strlen(domain) + 1;
  table[cookie_domain_hash(hts_span_of(domain)) & (mask - 1)] = 1;
  for (a = data, i = 0; *a != '\0'; a = cookie_nextfield(a), i++) {
    const hts_span d = cookie_field(a, 0);
    size_t h = cookie_domain_hash(d) & (mask - 1);

    while (table[h] != 0 && !cookie_same_domain(d, hosts[table[h] - 1].dom))
      h = (h + 1) & (mask - 1);
    if (table[h] == 0) {
      hosts[nh].dom = pool_end;
      (void) !hts_buf_put_span_clip(hts_buf_at(pool_end, d.len + 1),
                                    d); // sized to fit
      pool_end += d.len + 1;
      table[h] = ++nh;
    }
    recs[i].p = a;
    recs[i].len = (size_t) (cookie_nextfield(a) - a);
    recs[i].plen = cookie_field(a, 2).len;
    recs[i].pos = i;
    recs[i].host = table[h] - 1;
    recs[i].secure = cookie_is_secure(a);
    recs[i].kept = keep != NULL && cookie_key_in(keep, a);
    hosts[recs[i].host].count++;
    hosts[recs[i].host].bytes += recs[i].len;
    if (recs[i].host == 0 && self_len == 0 &&
        cookie_is_self(a, hts_span_of(cook_name), domain, hts_span_of(path))) {
      self_len = recs[i].len;
      self_pos = i;
    }
  }
  used = total - self_len;
  /* The most that evicting can free, so a hopeless set stops before it starts.
   */
  for (i = 0; i < nh; i++) {
    if (cookie_over_share(hosts[i].count, hosts[i].bytes))
      over[nover++] = i;
  }
  for (i = 0; i < n; i++) {
    const cookie_host_tally *const h = &hosts[recs[i].host];

    if (cookie_over_share(h->count, h->bytes) && !recs[i].kept &&
        recs[i].pos != self_pos)
      freeable += recs[i].len;
  }
  if (used > max_len - need + freeable)
    goto done;
  qsort(recs, n, sizeof(*recs), cookie_rec_cmp);
  for (i = 0; i < n; i++) {
    if (i == 0 || recs[i].host != recs[i - 1].host)
      hosts[recs[i].host].cur = i;
    hosts[recs[i].host].end = i + 1;
  }
  while (used > max_len - need) {
    cookie_host_tally *best = NULL;

    for (k = 0; k < nover; k++) {
      cookie_host_tally *const h = &hosts[over[k]];

      if (cookie_over_share(h->count, h->bytes) &&
          (best == NULL || h->bytes > best->bytes))
        best = h;
    }
    if (best == NULL)
      goto done; // no host is over its share, so the jar stays full
    while (best->cur < best->end &&
           (recs[best->cur].pos == self_pos || recs[best->cur].kept))
      best->cur++;
    if (best->cur >= best->end) {
      best->count = best->bytes = 0; // only kept or replaced records are left
      continue;
    }
    evict[recs[best->cur].pos] = 1;
    used -= recs[best->cur].len;
    best->count--;
    best->bytes -= recs[best->cur].len;
    best->cur++;
    gone++;
  }
  /* Cut the victims out in place; the write point never passes the read. */
  dst = data;
  for (a = data, i = 0; *a != '\0'; i++) {
    char *const next = cookie_nextfield(a);
    const size_t len = (size_t) (next - a);

    if (!evict[i]) {
      if (dst != a)
        memmove(dst, a, len);
      dst += len;
    }
    a = next;
  }
  *dst = '\0';
  if (evicted != NULL)
    *evicted += gone;
  ok = HTS_TRUE;
done:
  freet(recs);
  freet(hosts);
  freet(table);
  freet(over);
  freet(evict);
  freet(pool);
  return ok;
}

/* See htsbundle.h. The host-only flag is not part of a record's identity
   (RFC 6265 5.3 step 11). */
char *cookie_find_exact(char *s, const char *cook_name, const char *domain,
                        const char *path) {
  const hts_span name = hts_span_of(cook_name), p = hts_span_of(path);
  char *a;

  for (a = s; *a != '\0'; a = cookie_nextfield(a)) {
    if (cookie_is_self(a, name, domain, p))
      return a;
  }
  return NULL;
}

/* RFC 6265 5.1.4: does chk_path cover path on a "/" boundary? The query is
   not part of the path. */
static hts_boolean cookie_path_covers(hts_span chk, const char *path) {
  return hts_span_starts_with(hts_span_of(path), chk) &&
                 (hts_span_empty(chk) ||
                  hts_span_ends_with(chk, hts_span_of("/")) ||
                  path[chk.len] == '\0' || path[chk.len] == '/' ||
                  path[chk.len] == '?')
             ? HTS_TRUE
             : HTS_FALSE;
}

/* See htsbauth.h. */
hts_boolean cookie_is_secure_record(t_cookie *cookie, const char *cook_name,
                                    const char *domain, const char *path) {
  char buffer[8192];
  char host[COOKIE_MAX_DOMAIN];
  const char *new_dom;
  char *rec;

  if (!cookie_host(domain, HTS_SIZED(host)))
    return HTS_FALSE;
  new_dom = host[0] == '.' ? host + 1 : host;
  for (rec = cookie->data; *rec != '\0'; rec = cookie_nextfield((char *) rec)) {
    const char *rec_dom;

    if (!hts_span_eq(cookie_field(rec, 5), hts_span_of(cook_name)) ||
        !cookie_is_secure(rec))
      continue;
    rec_dom = cookie_get(HTS_SIZED(buffer), rec, 0);
    if ((cookie_domain_match(rec_dom, new_dom) ||
         cookie_domain_match(new_dom, rec_dom)) &&
        cookie_path_covers(cookie_field(rec, 2), path))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* See htsbauth.h. */
int cookie_remove(t_cookie *cookie, const char *cook_name, const char *domain,
                  const char *path) {
  char *a, *b;
  char host[COOKIE_MAX_DOMAIN];

  /* Same normalisation as cookie_set, or the pair would disagree on where a
     port-qualified domain was stored. */
  if (!cookie_host(domain, HTS_SIZED(host)))
    return 0; // nothing can be stored under it, so nothing to delete

  b = cookie_find_exact(cookie->data, cook_name, host, path);
  if (b) {
    a = cookie_nextfield(b);
    cookie_delete(b, cookie->max_len - (size_t) (b - cookie->data), a - b);
  }
  return 0;
}

/* See htsbauth.h. */
hts_boolean cookie_domain_match(const char *jar_dom, const char *host) {
  size_t dom_len;
  const size_t host_len = strlen(host);

  // a Netscape jar writes ".example.com" where RFC 6265 stores example.com
  if (jar_dom[0] == '.')
    jar_dom++;
  dom_len = strlen(jar_dom);
  // an empty domain is a suffix of every host, so it would match all of them
  if (dom_len == 0 || dom_len > host_len)
    return HTS_FALSE;
  if (hts_strcasecmp(jar_dom, host + host_len - dom_len) != 0)
    return HTS_FALSE;
  if (dom_len == host_len)
    return HTS_TRUE; // the same host
  /* Shorter than the host, so it is a parent domain only if the byte before it
     ends a label, for example "example.com" is no parent of wwwexample.com. */
  if (host[host_len - dom_len - 1] != '.')
    return HTS_FALSE;
  // an address has no parent domain, or "1.1" would reach 192.168.1.1
  if (hts_host_is_address(hts_span_at(host, host_len)))
    return HTS_FALSE;
  return HTS_TRUE;
}

/* See htsbauth.h. */
hts_boolean cookie_domain_same_site(const char *dom, const char *host) {
  char bare[COOKIE_MAX_DOMAIN];
  size_t len = strlen(host), dom_len;
  const char *reg;

  if (dom[0] == '.')
    dom++;
  // cookie_domain_match would strip a second dot
  if (dom[0] == '.' || !cookie_domain_match(dom, host))
    return HTS_FALSE;
  dom_len = strlen(dom);
  if (dom_len == len || !hts_psl_loaded())
    return HTS_TRUE;
  // the suffix list knows no trailing dot, and DOM ends like HOST
  if (len != 0 && host[len - 1] == '.') {
    len--;
    dom_len--;
  }
  if (!hts_buf_put_span(HTS_BUF(bare), hts_span_at(host, len)))
    return HTS_FALSE;
  reg = hts_psl_registrable_domain(bare);
  // DOM and REG both end HOST, so DOM covers REG when it is no shorter
  return reg != NULL && dom_len >= strlen(reg);
}

/* Is DOMAIN a public suffix such as "com"? A leading or trailing dot is
   ignored. */
static hts_boolean cookie_domain_is_suffix(const char *domain) {
  char dom[COOKIE_MAX_DOMAIN];
  size_t len;

  if (domain[0] == '.')
    domain++;
  len = strlen(domain);
  if (len != 0 && domain[len - 1] == '.')
    len--;
  if (len == 0 || !hts_psl_loaded() ||
      hts_host_is_address(hts_span_at(domain, len)))
    return HTS_FALSE;
  // no caller passes a longer one, and a clipped copy names another domain
  if (!hts_buf_put_span(HTS_BUF(dom), hts_span_at(domain, len)))
    return HTS_FALSE;
  hts_lowcase(dom);
  return hts_psl_registrable_domain(dom) == NULL;
}

/* See htsbauth.h. */
hts_boolean cookie_domain_allowed(const char *domain, const char *host) {
  char dom[COOKIE_MAX_DOMAIN];

  // a Netscape jar writes ".example.com" where RFC 6265 stores example.com
  if (domain[0] == '.')
    domain++;
  if (domain[0] == '\0' || !hts_buf_try_cpy(HTS_BUF(dom), domain))
    return HTS_FALSE;
  hts_lowcase(dom);
  if (strcmp(dom, host) == 0)
    return HTS_TRUE;
  return cookie_domain_same_site(dom, host);
}

/* RFC 6265bis 5.6.1 caps a cookie's life at 400 days, which also keeps the
   sum below from overflowing. */
#define COOKIE_MAX_LIFE ((int64_t) 400 * 24 * 3600)

/* Bound WHEN to (0, now + COOKIE_MAX_LIFE], because 0 means a session. */
static int64_t cookie_bound_expiry(int64_t when, int64_t now) {
  if (when > now + COOKIE_MAX_LIFE)
    return now + COOKIE_MAX_LIFE;
  return when < 1 ? 1 : when;
}

/* See htsbauth.h. */
hts_boolean cookie_max_age_time(const char *value, int64_t now, int64_t *when) {
  const hts_boolean negative = value[0] == '-';
  const char *const digits = value + (negative ? 1 : 0);
  const size_t ndigits = strspn(digits, "0123456789");
  int64_t delta = 0;
  size_t i;

  if (ndigits == 0 || digits[ndigits] != '\0')
    return HTS_FALSE;
  // saturate at the cap, so no delta is too large to read
  for (i = 0; i < ndigits && delta <= COOKIE_MAX_LIFE; i++)
    delta = delta * 10 + (digits[i] - '0');
  *when = negative || delta == 0 ? 1 : cookie_bound_expiry(now + delta, now);
  return HTS_TRUE;
}

/* See htsbauth.h. */
hts_boolean cookie_expires_time(const char *value, int64_t now, int64_t *when) {
  struct tm tm;

  // RFC 6265 5.1.1 reads a two-digit year below 70 as 20xx
  if (convert_time_rfc822_pivot(&tm, value, 69) == NULL)
    return HTS_FALSE;
  *when = cookie_bound_expiry(hts_utc_seconds(&tm), now);
  return HTS_TRUE;
}

/* Is s a non-empty run of decimal digits? */
static hts_boolean cookie_is_number(const char *s) {
  const size_t n = strspn(s, "0123456789");

  return n > 0 && s[n] == '\0';
}

/* Is s an expiry: digits, or empty for a session? */
static hts_boolean cookie_is_expiry(const char *s) {
  return cookie_is_number(s) || s[0] == '\0';
}

/* Return the expiry in field 4 of rec, or 0, a session, when it is not all
   digits. */
static int64_t cookie_record_expiry(const char *rec) {
  char buffer[8192];
  const char *const field = cookie_get(HTS_SIZED(buffer), rec, 4);
  int64_t when = 0;
  size_t i;

  if (!cookie_is_number(field))
    return 0;
  // saturate rather than overflow on a hand-edited value
  for (i = 0; field[i] != '\0' && when < INT64_MAX / 10 - 9; i++)
    when = when * 10 + (field[i] - '0');
  return when;
}

/* See htsbauth.h. */
hts_boolean cookie_sendable(const char *rec, hts_boolean https, int64_t now) {
  const int64_t expires = cookie_record_expiry(rec);

  if (expires != 0 && expires <= now)
    return HTS_FALSE;
  return https || !cookie_is_secure(rec);
}

/* First record from s on sent to domain and path and named cook_name, or any
   name when it is empty. NULL if none.
   .doubleclick.net     TRUE    /       FALSE   1999999999      id      A */
char *cookie_find(char *s, const char *cook_name, const char *domain, const char *path) {
  const hts_span name = hts_span_of(cook_name);
  char buffer[8192];
  char *a = s;

  while(*a) {
    if (hts_span_empty(name) || hts_span_eq(cookie_field(a, 5), name)) {
      const char *const chk_dom = cookie_get(HTS_SIZED(buffer), a, 0);

      /* The path below is byte-exact where the domain is not, because RFC 6265
         folds a host name and matches a path literally. */
      if (cookie_domain_same_site(chk_dom, domain) &&
          (!cookie_is_host_only(a) ||
           cookie_same_domain(hts_span_of(chk_dom), domain)) &&
          cookie_path_covers(cookie_field(a, 2), path))
        return a;
    }
    a = cookie_nextfield(a);
  }
  return NULL;
}

/* The next record, without str* calls, which strict ASan makes quadratic. */
char *cookie_nextfield(char *a) {
  while (*a != '\0' && *a != '\n')
    a++;
  while (*a == '\n')
    a++;
  return a;
}

/* Count a refused line, saturating like lineno. */
static void cookie_refuse(int *refused) {
  if (*refused < INT_MAX)
    (*refused)++;
}

/* Warn about the line just read, with fmt for -%K and cookies.txt, and count it
   in refused when not NULL. A bundle's warning gives the line number and
   reason, never a byte that can be secret. */
static void cookie_warn(httrackp *opt, const cookie_filter *filter,
                        const char *given, int *refused, const char *reason,
                        HTS_FORMAT_STRING const char *fmt, ...)
    HTS_PRINTF_FUN(6, 7);

static void cookie_warn(httrackp *opt, const cookie_filter *filter,
                        const char *given, int *refused, const char *reason,
                        HTS_FORMAT_STRING const char *fmt, ...) {
  va_list args;

  if (refused != NULL)
    cookie_refuse(refused);
  if (filter != NULL) {
    hts_log_print(opt, LOG_WARNING, "Bundle %s, line %d: %s", given,
                  filter->line, reason);
    return;
  }
  va_start(args, fmt);
  hts_log_vprint(opt, LOG_WARNING, fmt, args);
  va_end(args);
}

/* Copy Netscape-jar field <param> into dst, or count the line in refused and
   say so: a shortened domain or path would silently change where the cookie is
   sent. */
static hts_boolean cookie_load_field(httrackp *opt, hts_buf dst, hts_buf buffer,
                                     const char *line, int param,
                                     const char *field_name, const char *given,
                                     const cookie_filter *filter,
                                     int *refused) {
  const char *const value = cookie_get(buffer.p, buffer.size, line, param);
  const size_t len = strlen(value);

  if (len >= dst.size) {
    cookie_warn(opt, filter, given, refused, "a cookie field is too long",
                "Cookies: ignoring a line whose %s field is %d bytes "
                "(maximum %d): %s",
                field_name, (int) len, (int) dst.size - 1, given);
    return HTS_FALSE;
  }
  hts_buf_cpy(dst, value);
  return HTS_TRUE;
}

/* Read a line of fp into s without its LF or the CR before it. *len receives
   the whole length, even when the line did not fit. A NUL is stored as is. */
/* See htsbundle.h. */
text_src text_src_file(FILE *fp) {
  text_src src;

  memset(&src, 0, sizeof(src));
  src.fp = fp;
  return src;
}

/* See htsbundle.h. */
text_src text_src_mem(hts_span text) {
  text_src src;

  memset(&src, 0, sizeof(src));
  src.buf = text.p;
  src.len = text.len;
  return src;
}

/* The next byte of src, or EOF. */
static int text_src_getc(text_src *src) {
  int c;

  if (src->fp == NULL) {
    if (src->pos < src->len)
      return (unsigned char) src->buf[src->pos++];
    src->eof = HTS_TRUE;
    return EOF;
  }
  c = fgetc(src->fp);
  if (c == EOF) {
    src->eof = feof(src->fp) != 0;
    src->error = ferror(src->fp) != 0;
  }
  return c;
}

/* See htsbundle.h. */
void text_src_readline(text_src *src, hts_buf s, size_t *len) {
  size_t n = 0, total = 0;
  int c;

  while ((c = text_src_getc(src)) != EOF && c != '\n') {
    if (n + 1 < s.size)
      s.p[n++] = (char) c;
    total++;
  }
  if (n > 0 && s.p[n - 1] == '\r' && n == total) {
    n--;
    total--;
  }
  s.p[n] = '\0';
  *len = total;
}

/* Is this comment line one curl, wget, yt-dlp, a browser export or HTTrack
   writes, so that a rewrite loses nothing by dropping it? Runs of spaces and
   TABs compare as one space, and trailing ones are ignored. */
static hts_boolean cookie_known_comment(const char *line) {
  static const char *const known[] = {
      "# Netscape HTTP Cookie File",
      "# HTTP Cookie File",
      "# HTTP cookie file.",
      "# Written by HTTrack Website Copier",
      "# https://curl.se/docs/http-cookies.html",
      "# https://curl.haxx.se/docs/http-cookies.html",
      "# http://curl.haxx.se/rfc/cookie_spec.html",
      "# https://curl.haxx.se/rfc/cookie_spec.html",
      "# This file was generated by libcurl! Edit at your own risk.",
      "# http://www.netscape.com/newsref/std/cookie_spec.html",
      "# This is a generated file! Do not edit.",
      "# This file is generated by yt-dlp. Do not edit.",
      "# Edit at your own risk.",
  };
  // wget dates its header line
  static const char wget[] = "# Generated by Wget on ";
  char norm[128];
  size_t n = 0, i;
  hts_boolean cut = HTS_FALSE;

  for (; *line != '\0' && !cut; line++) {
    const hts_boolean blank = *line == ' ' || *line == '\t';

    if (blank && n > 0 && norm[n - 1] == ' ')
      continue;
    if (n + 1 >= sizeof(norm))
      cut = HTS_TRUE; // longer than any known line, so only wget's can match
    else
      norm[n++] = blank ? ' ' : *line;
  }
  if (n > 0 && norm[n - 1] == ' ')
    n--;
  norm[n] = '\0';
  if (strncmp(norm, wget, sizeof(wget) - 1) == 0)
    return HTS_TRUE;
  if (cut)
    return HTS_FALSE;
  for (i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
    if (strcmp(norm, known[i]) == 0)
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* The longest chain of links cookie_resolve follows, as the kernel does. */
#define COOKIE_MAX_LINKS 40

#ifndef _WIN32
/* See htscookie_selftest.h. */
hts_boolean cookie_link_foreign(uid_t link_uid, uid_t dir_uid, mode_t dir_mode,
                                uid_t euid) {
  return link_uid != euid && link_uid != dir_uid &&
         (dir_mode & (S_ISVTX | S_IWOTH)) == (S_ISVTX | S_IWOTH);
}
#endif

/* Copy into file the path that name names once the links at name itself are
   followed, so the load and the save find the same .bak. As in the kernel's
   rule, only those links are checked, and the folders are trusted as named.
   Returns NULL, or the words saying why name is refused. */
static const char *cookie_resolve(hts_buf file, const char *name) {
  static const char too_long[] = "too long a name";
#ifndef _WIN32
  static const char dangling[] = "a symbolic link to a missing file";
  static const char foreign[] =
      "another user's symbolic link in a shared folder";
  char BIGSTK target[CATBUFF_SIZE];
  struct stat st, dir;
  int links;
#endif

  if (!hts_buf_try_cpy(file, name))
    return too_long;
#ifndef _WIN32
  // links are read here, so the kernel's fs.protected_symlinks rule is too
  for (links = 0; lstat(file.p, &st) == 0 && S_ISLNK(st.st_mode); links++) {
    const ssize_t len = readlink(file.p, target, sizeof(target) - 1);
    char *const slash = strrchr(file.p, '/');

    if (len <= 0 || links == COOKIE_MAX_LINKS)
      return dangling;
    if ((size_t) len >= sizeof(target) - 1)
      return too_long;
    target[len] = '\0';
    // a relative target starts in the folder holding the link
    if (slash != NULL)
      slash[1] = '\0';
    else
      file.p[0] = '\0';
    if (stat(file.p[0] != '\0' ? file.p : ".", &dir) != 0)
      return dangling;
    if (cookie_link_foreign(st.st_uid, dir.st_uid, dir.st_mode, geteuid()))
      return foreign;
    if (target[0] == '/')
      file.p[0] = '\0';
    if (!hts_buf_try_cat(file, target))
      return too_long;
  }
  // a save would replace the link by a plain file
  if (links != 0 && stat(file.p, &st) != 0)
    return dangling;
#endif
  return NULL;
}

/* Warn, naming shown, and return HTS_TRUE when file is missing beside bak or
   empty beside a non-empty bak. */
static hts_boolean cookie_bak_stranded(httrackp *opt, const char *file,
                                       const char *bak, const char *shown) {
  if (!fexist_utf8(bak))
    return HTS_FALSE;
  if (!fexist_utf8(file)) {
    hts_log_print(opt, LOG_WARNING,
                  "Cookies: %s is missing but its .bak exists, so it is "
                  "not created until you restore or delete the .bak",
                  shown);
    return HTS_TRUE;
  }
  if (fsize_utf8(file) == 0 && fsize_utf8(bak) > 0) {
    hts_log_print(opt, LOG_WARNING,
                  "Cookies: %s is empty but its .bak is not, so it is "
                  "left unchanged until you restore or delete the .bak",
                  shown);
    return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* A Windows editor may put this UTF-8 byte order mark first. */
static const char cookie_bom[] = "\xEF\xBB\xBF";

/* Return where the pairs of a document.cookie line start, past blanks and a
   pasted "Cookie:" header name. */
static char *cookie_flat_start(char *line) {
  const char *rest;

  line += strspn(line, " \t");
  rest = line;
  if (hts_skip_prefix_ci(&rest, "Cookie:"))
    line += (rest - line) + strspn(rest, " \t");
  return line;
}

/* Does the first non-blank line of fp look like a document.cookie string?
 *quote receives the quote around that whole line, or 0. Rewinds fp. */
static hts_boolean cookie_is_flat(FILE *fp, int *quote) {
  char line[8192];
  hts_boolean first = HTS_TRUE;
  hts_boolean flat = HTS_FALSE;

  *quote = 0;
  while (fgets(line, sizeof(line), fp) != NULL) {
    char *p = line;
    const char *eq;
    size_t end;

    if (first && strncmp(p, cookie_bom, sizeof(cookie_bom) - 1) == 0)
      p += sizeof(cookie_bom) - 1;
    first = HTS_FALSE;
    if (p[strspn(p, HTS_BLANKS)] == '\0')
      continue;
    p += strspn(p, " \t");
    for (end = strlen(p); end > 0 && strchr(HTS_BLANKS, p[end - 1]); end--)
      ;
    // a browser console shows the string quoted
    if ((p[0] == '\'' || p[0] == '"') && end > 1 && p[end - 1] == p[0])
      *quote = *p++;
    p = cookie_flat_start(p);
    eq = strchr(p, '=');
    // a name holds no blank, so a Netscape line spaced instead of TABbed fails
    flat = p[0] != '#' && eq != NULL && strchr(p, '\t') == NULL &&
           p + strcspn(p, " ") >= eq;
    break;
  }
  rewind(fp);
  if (!flat)
    *quote = 0;
  return flat;
}

/* See htsbundle.h. */
hts_boolean cookie_url_host(const char *url, hts_buf dst) {
  const char *const rest = jump_protocol_const(url);
  const size_t len = (size_t) (hts_authority_end(rest) - rest);
  char adr[HTS_URLMAXSIZE];

  // file://C:/x names a Windows drive, not a host
  if (hts_starts_with_ci(url, "file:") && len == 2 &&
      hts_isalpha((unsigned char) rest[0]) &&
      (rest[1] == ':' || rest[1] == '|'))
    return HTS_FALSE;
  return hts_buf_put_span(HTS_BUF(adr), hts_span_at(rest, len)) &&
         cookie_host(adr, dst.p, dst.size);
}

/* A document.cookie string logs this many ignored cookies, then a count. */
#define COOKIE_FLAT_WARNINGS 10

/* Count one more ignored cookie in *ignored. Should it still be logged? */
static hts_boolean cookie_flat_ignore(int *ignored) {
  if (*ignored < INT_MAX)
    (*ignored)++;
  return *ignored <= COOKIE_FLAT_WARNINGS;
}

/* See htsbundle.h. */
hts_boolean cookie_flat_host_only(const char *cook_name) {
  return hts_starts_with_ci(cook_name, "__Host-");
}

/* See htsbundle.h. */
hts_boolean cookie_flat_pair(httrackp *opt, t_cookie *cookie, char *pair,
                             const char *host, const char *domain,
                             const cookie_attr *attr, const char *given,
                             int *ignored) {
  char *const eq = strchr(pair, '=');
  cookie_attr own = *attr;

  if (eq == NULL || eq == pair) {
    if (cookie_flat_ignore(ignored))
      hts_log_print(opt, LOG_WARNING,
                    "Cookies: ignoring a cookie with no name in %s", given);
    return HTS_FALSE;
  }
  *eq = '\0';
  // a browser set a "__Host-" cookie with no Domain, so only its host has it
  if (cookie_flat_host_only(pair)) {
    domain = host;
    own.host_only = HTS_TRUE;
  }
  // a browser lists the most specific path first, so the first one wins
  if (cookie_find_exact(cookie->data, pair, domain, "/") != NULL) {
    if (cookie_flat_ignore(ignored))
      hts_log_print(
          opt, LOG_WARNING,
          "Cookies: ignoring a repeated '%.64s' in %s, the first wins", pair,
          given);
    return HTS_FALSE;
  }
  if (cookie_set(cookie, pair, eq + 1, domain, "/", &own) != 0) {
    if (cookie_flat_ignore(ignored))
      hts_log_print(opt, LOG_WARNING,
                    "Cookies: ignoring '%.64s' in %s (not stored)", pair,
                    given);
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* See htsbundle.h. */
const char *cookie_flat_bind(const char *url, hts_buf host, cookie_attr *attr) {
  const char *domain;

  // read the scheme and host where the crawl does, past the leading blanks
  url = hts_typed_url_start(url);
  if (!cookie_url_host(url, host))
    return NULL;
  // an address or a public suffix has no parent domain to share cookies with
  domain = hts_host_is_address(hts_span_of(host.p))
               ? NULL
               : hts_psl_registrable_domain(host.p);
  attr->host_only = domain == NULL;
  attr->secure = hts_starts_with_ci(url, "https:");
  attr->http_only = HTS_FALSE;
  attr->expires = 0;
  return domain != NULL ? domain : host.p;
}

/* Load fp, a document.cookie string, as session cookies of the registrable
   domain of start_url. The file is never rewritten, because the save would
   turn it into a Netscape jar, so this returns COOKIE_LOAD_KEEP. */
static int cookie_load_flat(httrackp *opt, t_cookie *cookie, FILE *fp,
                            const char *given, const char *start_url, int quote,
                            hts_cookies_verdict *why) {
  char host[COOKIE_MAX_DOMAIN];
  char BIGSTK pair[COOKIE_MAX_PAIR + 2]; // name, '=', value and the NUL
  size_t len = 0;
  hts_boolean nul = HTS_FALSE, too_long = HTS_FALSE;
  hts_boolean line_start = HTS_TRUE;
  hts_boolean quoted = HTS_FALSE, quote_done = quote == 0;
  cookie_attr attr;
  const char *domain;
  int stored = 0, ignored = 0;
  size_t i;
  int c;

  domain = cookie_flat_bind(start_url, HTS_BUF(host), &attr);
  *why = domain != NULL ? HTS_COOKIES_KEPT_DOCUMENT_COOKIE
                        : HTS_COOKIES_KEPT_NO_START_URL;
  if (domain == NULL) {
    hts_log_print(opt, LOG_WARNING,
                  "Cookies: %s is a document.cookie string, but there is no "
                  "start URL to bind it to, so it is ignored",
                  given);
    return COOKIE_LOAD_KEEP;
  }

  for (i = 0; i < sizeof(cookie_bom) - 1; i++) {
    if (fgetc(fp) != (unsigned char) cookie_bom[i]) {
      rewind(fp);
      break;
    }
  }
  do {
    c = fgetc(fp);
    if (c != EOF && c != ';' && c != '\n') {
      // leading blanks are not counted against the room
      if (len == 0 && (c == ' ' || c == '\t' || c == '\r'))
        continue;
      if (len < sizeof(pair) - 1)
        pair[len++] = (char) c;
      else
        too_long = HTS_TRUE;
      if (c == '\0')
        nul = HTS_TRUE;
      continue;
    }
    if (too_long) {
      if (cookie_flat_ignore(&ignored))
        hts_log_print(opt, LOG_WARNING,
                      "Cookies: ignoring a cookie over %d bytes in %s",
                      (int) sizeof(pair) - 2, given);
    } else if (nul) {
      if (cookie_flat_ignore(&ignored))
        hts_log_print(opt, LOG_WARNING,
                      "Cookies: ignoring a cookie holding a NUL in %s", given);
    } else if (len > 0) {
      char *p = pair;

      while (len > 0 && strchr(" \t\r", pair[len - 1]) != NULL)
        len--;
      pair[len] = '\0';
      // the quotes around the first line, which cookie_is_flat found
      if (line_start && !quote_done && pair[0] == quote) {
        quote_done = quoted = HTS_TRUE;
        p++;
      }
      if (quoted && c != ';' && pair + len - 1 >= p && pair[len - 1] == quote)
        pair[--len] = '\0';
      if (line_start)
        p = cookie_flat_start(p);
      if (*p != '\0' && cookie_flat_pair(opt, cookie, p, host, domain, &attr,
                                         given, &ignored))
        stored++;
    }
    len = 0;
    nul = too_long = HTS_FALSE;
    if (c != ';')
      quoted = HTS_FALSE;
    line_start = c == '\n';
  } while (c != EOF);
  if (ignored > COOKIE_FLAT_WARNINGS)
    hts_log_print(opt, LOG_WARNING, "Cookies: ignored %d more cookies in %s",
                  ignored - COOKIE_FLAT_WARNINGS, given);
  if (ferror(fp))
    hts_log_print(opt, LOG_WARNING,
                  "Cookies: stopped reading before the end of %s", given);
  hts_log_print(opt, LOG_WARNING,
                "Cookies: loaded %d from the document.cookie string in %s for "
                "%s%s. HttpOnly cookies are missing: use a cookies.txt export, "
                "or paste the Cookie header from DevTools \"Copy as cURL\"",
                stored, given, domain,
                attr.host_only ? " alone" : " and its subdomains");
  return COOKIE_LOAD_KEEP;
}

/* Read the Netscape records from fp's position to its end into cookie, and
   name the file as given in warnings. A UTF-8 BOM is skipped on the first line
   when first_line is HTS_TRUE. filter, when not NULL, picks the records.
   Returns what cookie_load_from does. */
static int cookie_load_records(httrackp *opt, t_cookie *cookie, text_src *src,
                               const char *given, hts_boolean first_line,
                               cookie_filter *filter) {
  char buffer[8192];
  int refused = 0;
  hts_boolean keep = HTS_FALSE;
  char BIGSTK line[8192];
  const size_t line_max = COOKIE_MAX_LINE;
  int lineno = 0;
  // cookie_set stays below max_len, so only a jar full on entry ends the load
  const size_t used = strlen(cookie->data);
  // this load's records alone, so a line repeating one is caught
  t_cookie *seen = (t_cookie *) calloct(1, sizeof(t_cookie));

  if (seen != NULL) {
    seen->max_len = sizeof(seen->data);
  } else {
    hts_log_print(opt, LOG_WARNING,
                  "Cookies: out of memory, so %s is left unchanged", given);
    keep = HTS_TRUE;
  }
  // ferror ends the loop too, because a directory never reaches EOF
  while (!src->eof && !src->error && used < cookie->max_len &&
         (filter == NULL || filter->why == NULL)) {
    size_t len;

    // len counts what the buffer cut too, so this catches that line
    text_src_readline(src, HTS_BUF(line), &len);
    if (lineno < INT_MAX)
      lineno++;
    if (filter != NULL)
      filter->line++;
    if (first_line && len >= sizeof(cookie_bom) - 1 &&
        strncmp(line, cookie_bom, sizeof(cookie_bom) - 1) == 0) {
      len -= sizeof(cookie_bom) - 1;
      memmove(line, line + sizeof(cookie_bom) - 1,
              strlen(line) + 1 - (sizeof(cookie_bom) - 1));
    }
    first_line = HTS_FALSE;
    // a bundle is written for this run, so a damaged one stops it
    if (filter != NULL &&
        hts_span_has_control(
            hts_span_at(line, len < sizeof(line) ? len : sizeof(line) - 1),
            "\t")) {
      filter->why = "a cookie line holds a control byte";
    } else if (filter != NULL && len >= line_max) {
      filter->why = "a cookie line is too long";
    } else if (len >= line_max) {
      hts_log_print(opt, LOG_WARNING,
                    "Cookies: ignoring an over-long line "
                    "(%d bytes, maximum %d): %s",
                    (int) len, (int) line_max - 1, given);
      cookie_refuse(&refused);
    } else if (memchr(line, '\0', len) != NULL ||
               memchr(line, '\r', len) != NULL) {
      hts_log_print(opt, LOG_WARNING,
                    "Cookies: ignoring a line holding a NUL or a CR: %s",
                    given);
      cookie_refuse(&refused);
    } else if (line[strspn(line, " \t")] != '\0') {
      /* curl and browser exports mark an HttpOnly cookie this way */
      static const char httponly[] = COOKIE_HTTPONLY_PREFIX;
      // the length test is for the analyzer, strncmp stops at the NUL
      const hts_boolean is_httponly =
          len >= sizeof(httponly) - 1 &&
          strncmp(line, httponly, sizeof(httponly) - 1) == 0;
      const char *const rec = is_httponly ? line + sizeof(httponly) - 1 : line;

      if (rec[0] == '#') {
        if (!cookie_known_comment(rec)) {
          // no line text, because any part of it can hold a cookie value
          cookie_warn(opt, filter, given, &refused, "an unknown comment",
                      "Cookies: ignoring an unknown comment on line %d of %s",
                      lineno, given);
        }
      } else {
        char domain[COOKIE_MAX_DOMAIN];             // .netscape.com
        char path[COOKIE_MAX_PATH];                 // /
        char BIGSTK cook_name[COOKIE_MAX_PAIR + 1]; // MYCOOK
        char BIGSTK cook_value[8192];               // ID=toto,S=1234
        const char *p;
        int tabs = 0;

        for (p = strchr(rec, '\t'); p != NULL; p = strchr(p + 1, '\t'))
          tabs++;
        if (tabs < 6 || hts_span_empty(cookie_field(rec, 5))) {
          cookie_warn(opt, filter, given, &refused,
                      "a cookie line has fewer than 7 fields or no name",
                      "Cookies: ignoring a line with fewer than 7 "
                      "fields or no name: %s",
                      given);
        } else if (tabs > 7 ||
                   (tabs == 7 &&
                    !hts_span_eq(cookie_field(rec, 7),
                                 hts_span_of(COOKIE_HTTPONLY_FIELD)))) {
          // a TAB in the value, because only HTTrack writes an eighth field
          cookie_warn(opt, filter, given, &refused,
                      "a cookie line has more than 7 fields",
                      "Cookies: ignoring a line with more than 7 "
                      "fields: %s",
                      given);
        } else if (!cookie_is_expiry(cookie_get(HTS_SIZED(buffer), rec, 4))) {
          cookie_warn(opt, filter, given, &refused,
                      "a cookie expiry is not a whole number",
                      "Cookies: ignoring a line whose expiry is not a "
                      "whole number: %s",
                      given);
        } else if (cookie_load_field(opt, HTS_BUF(domain), HTS_BUF(buffer), rec,
                                     0, "domain", given, filter, &refused) &&
                   cookie_load_field(opt, HTS_BUF(path), HTS_BUF(buffer), rec,
                                     2, "path", given, filter, &refused) &&
                   cookie_load_field(opt, HTS_BUF(cook_name), HTS_BUF(buffer),
                                     rec, 5, "name", given, filter, &refused) &&
                   cookie_load_field(opt, HTS_BUF(cook_value), HTS_BUF(buffer),
                                     rec, 6, "value", given, filter,
                                     &refused)) {
          cookie_attr attr;
          char host[COOKIE_MAX_DOMAIN];
          const hts_boolean repeated =
              seen != NULL && cookie_host(domain, HTS_SIZED(host)) &&
              cookie_find_exact(seen->data, cook_name, host, path) != NULL;

          attr.host_only = cookie_is_host_only(rec);
          attr.secure = cookie_is_secure(rec);
          attr.http_only = is_httponly || tabs == 7;
          attr.expires = cookie_record_expiry(rec);
          // an expired one is skipped, because a browser drops it too
          if ((attr.expires == 0 || attr.expires > (int64_t) time(NULL)) &&
              (filter == NULL ||
               filter->admit(filter, cookie, repeated, cook_name, cook_value,
                             domain, path, &attr))) {
            // cookie_set stores it host-only
            if (!attr.host_only && cookie_domain_is_suffix(domain))
              cookie_warn(opt, filter, given, NULL,
                          "a cookie for a public suffix is now host-only",
                          "Cookies: '%.64s' for the public suffix %s is "
                          "now host-only: %s",
                          cook_name, domain, given);
            // the last one wins, as curl reads it, but a rewrite loses one
            if (repeated)
              cookie_warn(
                  opt, filter, given, &refused, "a cookie appears twice",
                  "Cookies: '%.64s' appears twice in %s", cook_name, given);
            // a saved jar must come back whole, a bundle keeps the headroom
            if (cookie_set_impl(cookie, cook_name, cook_value, domain, path,
                                &attr, HTS_FALSE, NULL, NULL,
                                filter == NULL) != 0) {
              // with full_skips, the bundles alone fit, so -%K filled the jar
              if (filter != NULL && filter->full_skips)
                cookie_warn(opt, filter, given, NULL,
                            "the cookie jar is full, so a cookie is left out",
                            "Cookies: the jar is full: %s", given);
              else if (filter != NULL)
                filter->why = "the cookie jar did not store a cookie";
              else
                hts_log_print(opt, LOG_WARNING,
                              "Cookies: the jar did not store '%.64s' from "
                              "%s",
                              cook_name, given);
              cookie_refuse(&refused);
            } else if (seen != NULL && !repeated) {
              (void) cookie_set(seen, cook_name, "", domain, path, NULL);
            }
          }
        }
      }
    }
  }
  if (!src->eof && (filter == NULL || filter->why == NULL))
    cookie_warn(opt, filter, given, &refused, "stopped reading before the end",
                "Cookies: stopped reading before the end of %s", given);
  freet(seen);
  return keep ? COOKIE_LOAD_KEEP : refused;
}

/* cookie_load_from without the IE jars. *why receives the verdict. */
static int cookie_load_file(httrackp *opt, t_cookie *cookie, const char *given,
                            const char *start_url, hts_cookies_verdict *why) {
  char file[CATBUFF_SIZE];
  char bak[CATBUFF_SIZE];
  const char *refused;
  int quote = 0;
  FILE *fp;

  *why = HTS_COOKIES_REWRITTEN;
  refused = cookie_resolve(HTS_BUF(file), given);
  if (refused != NULL) {
    hts_log_print(opt, LOG_WARNING,
                  "Cookies: %s is %s, so it is left unchanged", given, refused);
    *why = HTS_COOKIES_KEPT_DANGLING_LINK;
    return COOKIE_LOAD_KEEP;
  }
  if (slprintfbuff(bak, sizeof(bak), "%s.bak", file) &&
      cookie_bak_stranded(opt, file, bak, given)) {
    *why = fexist_utf8(file) ? HTS_COOKIES_KEPT_EMPTY_BESIDE_BAK
                             : HTS_COOKIES_KEPT_MISSING_BESIDE_BAK;
    return COOKIE_LOAD_KEEP;
  }
  fp = FOPEN(file, "rb");
  if (fp != NULL && start_url != NULL && cookie_is_flat(fp, &quote)) {
    const int ret =
        cookie_load_flat(opt, cookie, fp, given, start_url, quote, why);

    fclose(fp);
    return ret;
  }
  if (fp) {
    text_src src = text_src_file(fp);
    const int ret = cookie_load_records(opt, cookie, &src, given,
                                        /* first_line */ HTS_TRUE, NULL);

    fclose(fp);
    if (ret == COOKIE_LOAD_KEEP)
      *why = HTS_COOKIES_KEPT_UNREADABLE;
    return ret;
  } else if (errno != ENOENT) {
    // the file exists, so a rewrite would replace what was never read
    hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                  "Cookies: could not read %s, so it is left unchanged", given);
    *why = HTS_COOKIES_KEPT_UNREADABLE;
    return COOKIE_LOAD_KEEP;
  }
  *why = HTS_COOKIES_CREATED;
  return -1;
}

/* See htsbauth.h. */
int cookie_load(httrackp *opt, t_cookie *cookie, const char *fpath,
                const char *name) {
  return cookie_load_from(opt, cookie, fpath, name, NULL);
}

/* See htsbauth.h. */
int cookie_load_from(httrackp *opt, t_cookie *cookie, const char *fpath,
                     const char *name, const char *start_url) {
  char catbuff[CATBUFF_SIZE];

  // Merge any IE cookies first
#ifdef _WIN32
  {
    WIN32_FIND_DATAW find;
    HANDLE h;
    char pth[HTS_URLMAXSIZE];
    LPWSTR wpth;

    strcpybuff(pth, fpath);
    strcatbuff(pth, "*@*.txt");
    // Wide glob so a long or non-ASCII IE-cookie folder is scanned (#133).
    wpth = hts_pathToUCS2(pth);
    h = wpth != NULL ? FindFirstFileW(wpth, &find) : INVALID_HANDLE_VALUE;
    freet(wpth);
    if (h != INVALID_HANDLE_VALUE) {
      do {
        if (!(find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
          if (!(find.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM)) {
            // cFileName is UTF-16: convert to UTF-8 so the mirror path and
            // file wrappers stay UTF-8 (no CP_ACP mojibake).
            char *u = hts_convertUCS2StringToUTF8(find.cFileName, -1);
            FILE *fp = u != NULL && hts_fpath_join(HTS_BUF(catbuff), fpath, u)
                           ? FOPEN(catbuff, "rb")
                           : NULL;

            if (fp) {
              char cook_name[256];
              char cook_value[1000];
              char domainpathpath[512];
              char dummy[512];

              lien_adrfil af; // host + path (/)
              int cookie_merged = 0;

              // Read all cookies
              while(!feof(fp)) {
                cook_name[0] = cook_value[0] = domainpathpath[0]
                = dummy[0] = af.adr[0] = af.fil[0] = '\0';
                linput(fp, HTS_BUF_N(cook_name, 250));
                if (!feof(fp)) {
                  linput(fp, HTS_BUF_N(cook_value, 250));
                  if (!feof(fp)) {
                    int i;

                    linput(fp, HTS_BUF_N(domainpathpath, 500));
                    /* Read 6 other useless values */
                    for(i = 0; !feof(fp) && i < 6; i++) {
                      linput(fp, HTS_BUF_N(dummy, 500));
                    }
                    if (strnotempty(cook_name)
                        && strnotempty(cook_value)
                        && strnotempty(domainpathpath)) {
                      if (ident_url_absolute(domainpathpath, &af) >= 0) {
                        if (cookie_add(cookie, cook_name, cook_value, af.adr,
                                       af.fil) != 0) {
                          hts_log_print(opt, LOG_WARNING,
                                        "Cookies: the jar did not store "
                                        "'%.64s' from %s",
                                        cook_name, u);
                        }
                        cookie_merged = 1;
                      }
                    }
                  }
                }
              }
              fclose(fp);
              if (cookie_merged) /* catbuff still holds the path read */
                UNLINK(catbuff);
            }                   // if fp
            freet(u);
          }
      } while (FindNextFileW(h, &find));
      FindClose(h);
    }
  }
#endif

  // then cookies.txt
  {
    hts_cookies_verdict why;

    /* keep the jar: a save must not overwrite a file we could not open */
    if (!hts_fpath_join(HTS_BUF(catbuff), fpath, name)) {
      hts_log_print(opt, LOG_WARNING, "Cookies: the path %s%s is too long",
                    fpath, name);
      return COOKIE_LOAD_KEEP;
    }
    return cookie_load_file(opt, cookie, catbuff, start_url, &why);
  }
}

HTSEXT_API hts_cookies_verdict hts_cookies_file_verdict(const char *path,
                                                        const char *start_url,
                                                        int *lost) {
  char catbuff[CATBUFF_SIZE];
  hts_cookies_verdict why = HTS_COOKIES_KEPT_UNREADABLE;
  hts_filetime_t when;
  const char *given;
  t_cookie *jar;
  int ret;

  if (lost != NULL)
    *lost = 0;
  if (path == NULL || *path == '\0')
    return HTS_COOKIES_KEPT_UNREADABLE;
  if (!hts_fpath_join(HTS_BUF(catbuff), "", path))
    return HTS_COOKIES_KEPT_UNREADABLE;
  given = catbuff;
  // a FIFO or a device would block the read or never end it
  if (hts_file_mtime(given, &when) && !when.is_plain_file)
    return HTS_COOKIES_KEPT_NOT_A_FILE;
  jar = (t_cookie *) calloct(1, sizeof(t_cookie));
  if (jar == NULL)
    return HTS_COOKIES_KEPT_UNREADABLE;
  jar->max_len = COOKIE_MAX_JAR;
  // httpmirror always passes a start URL
  ret = cookie_load_file(HTS_LOG_QUIET, jar, given,
                         start_url != NULL ? start_url : "", &why);
  freet(jar);
  if (ret > 0) {
    if (lost != NULL)
      *lost = ret;
    return HTS_COOKIES_KEPT_LINES_LOST;
  }
  return why;
}

/* See htsbundle.h. */
void cookie_load_stream(httrackp *opt, t_cookie *cookie, text_src *src,
                        const char *given, cookie_filter *filter) {
  (void) cookie_load_records(opt, cookie, src, given,
                             /* first_line */ HTS_FALSE, filter);
}

/* Write the jar beside file, back file up to bak unless bak is NULL, then
   move the new jar over file. Return 0, or -1 after a warning naming name. */
static int cookie_commit(httrackp *opt, t_cookie *cookie, const char *file,
                         const char *bak, const char *name) {
  char tmp[CATBUFF_SIZE];

  if (!cookie_tmpname(HTS_BUF(tmp), file)) {
    hts_log_print(opt, LOG_WARNING,
                  "Cookies: cannot rewrite %s because its name is too long",
                  name);
    return -1;
  }
  (void) UNLINK(tmp);
  if (cookie_write(cookie, tmp) != 0) {
    hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                  "Cookies: could not write %s, so %s is unchanged", tmp, name);
    (void) UNLINK(tmp);
    return -1;
  }
  // the file may have changed since the load checked it
  if (bak != NULL && cookie_bak_stranded(opt, file, bak, name)) {
    (void) UNLINK(tmp);
    return -1;
  }
  if (bak != NULL && fexist_utf8(file) && !cookie_backup(file, bak)) {
    hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                  "Cookies: could not back up %s, so it is unchanged", name);
    (void) UNLINK(tmp);
    return -1;
  }
  if (!cookie_replace(tmp, file)) {
    hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                  "Cookies: could not replace %s, so it is unchanged", name);
    (void) UNLINK(tmp);
    return -1;
  }
  return 0;
}

/* Save the jar over name as cookie_save does, keeping the old content in
   name's .bak when keep_bak is HTS_TRUE. */
static int cookie_save_to(httrackp *opt, t_cookie *cookie, const char *name,
                          hts_boolean keep_bak) {
  char file[CATBUFF_SIZE];
  char bak[CATBUFF_SIZE];
  const char *const refused =
      cookie_resolve(HTS_BUF(file), fconv(bak, sizeof(bak), name));

  if (refused != NULL) {
    hts_log_print(opt, LOG_WARNING,
                  "Cookies: cannot rewrite %s, because it is %s", name,
                  refused);
    return -1;
  }
  // an empty jar still empties an existing file, or a deleted cookie survives
  if (!strnotempty(cookie->data) && !fexist_utf8(file))
    return 0;
  if (keep_bak && !slprintfbuff(bak, sizeof(bak), "%s.bak", file)) {
    hts_log_print(opt, LOG_WARNING,
                  "Cookies: cannot rewrite %s because its name is too long",
                  name);
    return -1;
  }
  return cookie_commit(opt, cookie, file, keep_bak ? bak : NULL, name);
}

/* See htsbauth.h. */
int cookie_save(httrackp *opt, t_cookie *cookie, const char *name) {
  return cookie_save_to(opt, cookie, name, HTS_FALSE);
}

/* See htsbauth.h. */
void cookie_save_replacing(httrackp *opt, t_cookie *cookie, const char *name) {
  (void) cookie_save_to(opt, cookie, name, HTS_TRUE);
}

// Insert string ins before s. s_size is the capacity of the buffer at s.
void cookie_insert(char *s, size_t s_size, const char *ins) {
  char *buff;

  if (strnotempty(s) == 0) { // nothing there yet: just concatenate
    strlcatbuff(s, ins, s_size);
  } else {
    buff = (char *) malloct(strlen(s) + 1);
    if (buff) {
      strlcpybuff(buff, s, strlen(s) + 1); // temporary copy of s
      strlcpybuff(s, ins, s_size);         // write ins
      strlcatbuff(s, buff, s_size);        // then the saved content
      freet(buff);
    }
  }
}

// Delete the substring of s at position pos. s_size is the capacity at s.
void cookie_delete(char *s, size_t s_size, size_t pos) {
  char *buff;

  if (strnotempty(s + pos) == 0) { // nothing after pos: truncate
    s[0] = '\0';
  } else {
    buff = (char *) malloct(strlen(s + pos) + 1);
    if (buff) {
      strlcpybuff(buff, s + pos, strlen(s + pos) + 1); // temporary copy
      strlcpybuff(s, buff, s_size);                    // overwrite from start
      freet(buff);
    }
  }
}

/* Pointer identity tells cookie_get a missing field from an empty one. */
static const char cookie_no_field[] = "";

/* See htsbundle.h. */
hts_span cookie_field(const char *line, int n) {
  const char *p = line;
  int i;

  while (*p == '\n')
    p++;
  /* A negative N reads field 0. */
  for (i = 0;; i++) {
    size_t len = 0;

    // not strcspn, for the reason cookie_nextfield gives
    while (p[len] != '\0' && p[len] != '\t' && p[len] != '\n')
      len++;

    // cookie_get has always read "a<TAB>" as one field, so no empty last field
    if (p[len] != '\t' && (i < n || len == 0))
      return hts_span_at(cookie_no_field, 0);
    if (i >= n)
      return hts_span_at(p, len);
    p += len + 1;
  }
}

// Return field <param> (0-based, tab-separated) of the cookie line cookie_base,
// into buffer. ex: cookie_get("ceci est<tab>un<tab>exemple", 1) returns "un".
const char *cookie_get(char *buffer, size_t buffer_size,
                       const char *cookie_base, int param) {
  const hts_span field = cookie_field(cookie_base, param);

  assertf(buffer_size != 0);
  if (field.p == cookie_no_field)
    return cookie_no_field;
  /* only a caller with a buffer under COOKIE_MAX_LINE can clip here */
  (void) !hts_buf_put_span_clip(hts_buf_at(buffer, buffer_size), field);
  return buffer;
}

// fin cookies

// -- basic auth --

/* First stored credential whose prefix starts key, or NULL. */
static char *bauth_find(t_cookie *cookie, const char *key) {
  bauth_chain *chain = &cookie->auth;

  for (; chain != NULL; chain = chain->next) {
    if (strnotempty(chain->prefix) &&
        strncmp(key, chain->prefix, strlen(chain->prefix)) == 0)
      return chain->auth;
  }
  return NULL;
}

/* déclarer un répertoire comme possédant une authentification propre */
hts_boolean bauth_add(t_cookie *cookie, const char *adr, const char *fil,
                      const char *auth) {
  char buffer[HTS_URLMAXSIZE * 2];

  if (cookie) {
    char *prefix = bauth_prefix(HTS_SIZED(buffer), adr, fil);

    if (prefix == NULL)
      return HTS_FALSE;
    /* exact scheme: an http entry must not hide an https login */
    if (bauth_find(cookie, prefix))
      return HTS_TRUE;
    {
      bauth_chain *chain = &cookie->auth;

      /* A clipped prefix matches more URLs than were authenticated. */
      if (strlen(prefix) >= sizeof(chain->prefix) ||
          strlen(auth) >= sizeof(chain->auth)) {
        return HTS_FALSE;
      }

      /* fin de la chaine */
      while(chain->next)
        chain = chain->next;
      chain->next = (bauth_chain *) calloct(sizeof(bauth_chain), 1);
      if (chain->next) {
        chain = chain->next;
        chain->next = NULL;
        strcpybuff(chain->auth, auth);
        strcpybuff(chain->prefix, prefix);
        return HTS_TRUE;
      }
    }
  }
  return HTS_FALSE;
}

/* See htsbauth.h. */
hts_boolean bauth_known(t_cookie *cookie, const char *adr, const char *auth) {
  char buffer[HTS_URLMAXSIZE * 2];

  if (cookie) {
    /* the key of the site's root: every folder key of the site starts so */
    const char *const site = bauth_prefix(HTS_SIZED(buffer), adr, "/");
    const bauth_chain *chain = &cookie->auth;

    if (site == NULL)
      return HTS_FALSE;
    for (; chain != NULL; chain = chain->next) {
      if (strncmp(chain->prefix, site, strlen(site)) == 0 &&
          strcmp(chain->auth, auth) == 0)
        return HTS_TRUE;
    }
  }
  return HTS_FALSE;
}

/* Release the heap tail of the list; the head node is embedded in the jar. */
void bauth_free(t_cookie *cookie) {
  if (cookie != NULL) {
    bauth_chain *chain = cookie->auth.next;

    cookie->auth.next = NULL;
    while (chain != NULL) {
      bauth_chain *const next = chain->next;

      freet(chain);
      chain = next;
    }
  }
}

/* tester adr et fil, et retourner authentification si nécessaire */
/* sinon, retourne NULL */
char *bauth_check(t_cookie * cookie, const char *adr, const char *fil) {
  char buffer[HTS_URLMAXSIZE * 2];

  if (cookie) {
    char *prefix = bauth_prefix(HTS_SIZED(buffer), adr, fil);
    char *found;
    const char *rest = adr;

    if (prefix == NULL)
      return NULL;
    found = bauth_find(cookie, prefix);
    /* an http login may follow a redirect to https, never the reverse */
    if (found == NULL && hts_skip_prefix_ci(&rest, "https://")) {
      prefix = bauth_prefix(HTS_SIZED(buffer), rest, fil);
      if (prefix != NULL)
        found = bauth_find(cookie, prefix);
    }
    return found;
  }
  return NULL;
}

/* Does a stored key cover KEY once urlhack cuts "www." from both hosts? */
static hts_boolean bauth_find_merged(t_cookie *cookie, const char *key) {
  const size_t scheme_len = strcspn(key, ":") + 3;
  const char *const host = jump_normalized_const(key);
  const size_t host_len = strcspn(host, "/");
  const bauth_chain *chain = &cookie->auth;

  for (; chain != NULL; chain = chain->next) {
    const char *const stored = jump_normalized_const(chain->prefix);
    const size_t stored_len = strcspn(stored, "/");

    /* a host ignores case, a path does not */
    if (strnotempty(chain->prefix) &&
        strncmp(chain->prefix, key, scheme_len) == 0 &&
        stored_len == host_len &&
        hts_span_eq_ci(hts_span_at(stored, stored_len),
                       hts_span_at(host, host_len)) &&
        strncmp(host + host_len, stored + stored_len,
                strlen(stored + stored_len)) == 0)
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Contract in htsbauth.h. */
hts_boolean bauth_covers_merged(t_cookie *cookie, const char *adr,
                                const char *fil) {
  char buffer[HTS_URLMAXSIZE * 2];
  const char *rest = adr;

  if (cookie == NULL)
    return HTS_FALSE;
  if (bauth_prefix(HTS_SIZED(buffer), adr, fil) != NULL &&
      bauth_find_merged(cookie, buffer))
    return HTS_TRUE;
  /* as in bauth_check(), an http login also covers https */
  return hts_skip_prefix_ci(&rest, "https://") &&
         bauth_prefix(HTS_SIZED(buffer), rest, fil) != NULL &&
         bauth_find_merged(cookie, buffer);
}

/* Contract in htsbauth.h. */
char *bauth_prefix(char *prefix, size_t size, const char *adr,
                   const char *fil) {
  const char *const host = jump_identification_const(adr);
  /* the key carries the scheme, so a login never crosses http, https and ftp */
  const char *const scheme = hts_starts_with_ci(adr, "https://") ? "https://"
                             : hts_starts_with_ci(adr, "ftp://") ? "ftp://"
                                                                 : "http://";
  const size_t used = strlen(scheme) + strlen(host);
  char *a;

  /* a clipped prefix matches URLs nobody authenticated, so refuse instead */
  if (used >= size || strlen(fil) >= size - used) {
    if (size != 0)
      prefix[0] = '\0';
    return NULL;
  }
  strlcpybuff(prefix, scheme, size);
  strlcatbuff(prefix, host, size);
  strlcatbuff(prefix, fil, size);
  a = strchr(prefix, '?');
  if (a)
    *a = '\0';
  /* the link table merges "//" in a path, so the key must too */
  {
    char prev = '\0';

    a = prefix + used;
    for (const char *r = a; *r != '\0'; prev = *r++) {
      if (*r != '/' || prev != '/')
        *a++ = *r;
    }
    *a = '\0';
  }
  if (strchr(prefix, '/')) {
    a = hts_lastcharptr(prefix);
    while(*a != '/')
      a--;
    *(a + 1) = '\0';
  }
  return prefix;
}
