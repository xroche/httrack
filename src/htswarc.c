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
/* HTTrack WARC/1.1 output writer (ISO 28500). See warc.h.
   The response record stores the body verbatim, as received: Content-Encoding
   kept, only the hop-by-hop Transfer-Encoding dropped, Content-Length rewritten
   to the stored length (like wget --warc / Heritrix). */
/* ------------------------------------------------------------ */

#include "htswarc.h"

#include "htscore.h"
#include "htslib.h"
#include "htslines.h"
#include "htsio.h"
#include "htsback.h"
#include "htscharset.h"
#include "htstools.h"
#include "htssafe.h"
#include "htsarrays.h"
#include "htszlib.h"
#include "coucal/coucal.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#if HTS_USEOPENSSL
#include <openssl/evp.h>
#include <openssl/rand.h>
#endif

/* opt->state.warc value meaning "no writer, and do not open one": the open
   failed, or the session is done with the archive. */
#define WARC_DISABLED ((void *) ~(uintptr_t) 0)
/* Same, for an archive that lost a record or could not be created. */
#define WARC_LOST ((void *) (~(uintptr_t) 0 - 1))

/* Does opt->state.warc hold a writer? */
static hts_boolean warc_live(const void *state) {
  return state != NULL && state != WARC_DISABLED && state != WARC_LOST;
}

/* Suffix of the in-progress archive when a previous one must survive it. */
#define WARC_TMP_SUFFIX ".tmp"

struct warc_writer {
  FILE *f;
  httrackp *opt;   /* kept for close-time logging (warc_wacz_package) */
  int gz;          /* 1: one gzip member per record; 0: raw */
  uint64_t offset; /* running byte offset (member starts, for a future index) */
  uint64_t counter; /* monotonic record counter */
  uint64_t rng;     /* PRNG state for the UUID fallback */
  char info_id[64]; /* warcinfo WARC-Record-ID, referenced by every record */
  coucal seen;      /* base32 payload digest -> "uri\001date" (revisit dedup) */
  /* --warc-max-size rotation: NAME-00000.warc.gz, -00001, ... (wget-style). */
  uint64_t max_size;   /* rotate once a segment reaches this; 0: single file */
  char *seg_base;      /* segment path without the .warc[.gz] suffix, or NULL */
  const char *seg_ext; /* ".warc.gz" or ".warc" */
  unsigned seg;        /* current segment number */
  char *info_fields;   /* warcinfo body, re-emitted at each new segment */
  /* --warc-cdx: accumulate one CDXJ line per response/revisit/resource record,
     sorted (LC_ALL=C) and written to <base>.cdx at close. */
  int cdx_on;       /* --warc-cdx enabled */
  char *cdx_path;   /* <base>.cdx output path, or NULL */
  char *cur_seg;    /* basename of the current segment file (CDXJ filename) */
  TypedArray(char *) cdx_lines; /* NUL-terminated CDXJ lines (no newline) */
  /* --wacz: at crawl end, package the segment(s) + .cdx + a generated
     pages.jsonl into <base>.wacz (WACZ 1.1.1). SHA-256 needs OpenSSL. */
  int wacz_on;          /* --wacz enabled (and OpenSSL present) */
  char *base_path;      /* resolved archive path minus .warc[.gz] suffix */
  const char *base_ext; /* ".warc.gz" or ".warc" (static) */
  char *arc_path;    /* full single-file archive path (NULL under rotation) */
  /* A re-run must not destroy an archive it cannot replace (#759). */
  hts_boolean protect_prev;   /* previous archive present: build in a temp */
  hts_boolean opened;         /* open completed; a failed one swaps nothing */
  hts_boolean failed;         /* a record or segment was lost: swap nothing */
  hts_boolean reported; /* a loss was logged: log no more, index nothing */
  uint64_t unbacked_revisits; /* URLs this pass didn't capture here: an
                                  unbacked revisit, or nothing written at all */
  TypedArray(char *) page_lines; /* one JSON line per 200 text/html response */
  char *main_url;  /* first captured page URL (datapackage mainPageUrl) */
  char *main_date; /* its WARC-Date (mainPageDate) */
};

/* A 32-bit offset misindexes records past 4GB, as on LLP64 `unsigned long`. */
HTS_STATIC_ASSERT(sizeof(((struct warc_writer *) 0)->offset) >= 8,
                  warc_offset_is_64bit);

const char *warc_truncated_reason(int code) {
  switch (code) {
  case WARC_TRUNC_LENGTH:
    return "length";
  case WARC_TRUNC_TIME:
    return "time";
  case WARC_TRUNC_DISCONNECT:
    return "disconnect";
  default:
    return NULL;
  }
}

/* ---- growable byte buffer (overflow-safe, project allocators) ---- */

typedef TypedArray(char) wbuf;

static void wbuf_free(wbuf *b) { TypedArrayFree(*b); }

static hts_span wbuf_span(const wbuf *b) {
  return hts_span_at(TypedArrayElts(*b), TypedArraySize(*b));
}

/* Append n bytes; returns 0 on success, -1 on OOM/overflow. */
static int wbuf_add(wbuf *b, const void *p, size_t n) {
  if (!TypedArrayReserve(*b, n))
    return -1;
  TypedArrayAppend(*b, (const char *) p, n);
  return 0;
}

static int wbuf_add_span(wbuf *b, hts_span s) {
  return wbuf_add(b, s.p, s.len);
}

static int wbuf_puts(wbuf *b, const char *s) {
  return wbuf_add_span(b, hts_span_of(s));
}

static int wbuf_printf(wbuf *b, HTS_FORMAT_STRING const char *fmt, ...)
    HTS_PRINTF_FUN(2, 3);

/* A header line carrying a URL has no useful bound, and giving up here loses
   the whole record, so anything past the stack buffer is formatted into the
   wbuf itself rather than rejected (#785). */
static int wbuf_printf(wbuf *b, HTS_FORMAT_STRING const char *fmt, ...) {
  char tmp[1024];
  size_t need;
  int n;
  va_list ap;
  va_start(ap, fmt);
  n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
  va_end(ap);
  if (n < 0)
    return -1;
  if ((size_t) n < sizeof(tmp))
    return wbuf_add(b, tmp, (size_t) n);
  need = (size_t) n + 1; /* +1: vsnprintf always writes the NUL */
  if (!TypedArrayReserve(*b, need))
    return -1;
  va_start(ap, fmt);
  n = vsnprintf(&TypedArrayTail(*b), need, fmt, ap);
  va_end(ap);
  /* Never advance past what was reserved, whatever the second pass returns. */
  if (n < 0 || (size_t) n >= need)
    return -1;
  /* The NUL is scratch, overwritten by the next append. */
  TypedArraySize(*b) += (size_t) n;
  return 0;
}

/* ---- gzip-per-record member writer (mirrors ae_write_packed) ---- */

typedef struct {
  warc_writer *w;
  z_stream strm;
  int active; /* deflate stream initialized */
} member;

static int member_begin(member *m, warc_writer *w) {
  m->w = w;
  m->active = 0;
  if (w->gz) {
    memset(&m->strm, 0, sizeof(m->strm));
    /* windowBits=31 => full RFC1952 gzip member */
    if (deflateInit2(&m->strm, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 31, 8,
                     Z_DEFAULT_STRATEGY) != Z_OK)
      return -1;
    m->active = 1;
  }
  return 0;
}

static int member_write(member *m, hts_span s) {
  size_t n = s.len;
  if (!m->w->gz)
    return hts_fwrite_span(s, m->w->f) ? 0 : -1;
  m->strm.next_in = (const Bytef *) s.p;
  while (n > 0) {
    unsigned char out[8192];
    size_t got;
    uInt chunk = (n > (uInt) -1) ? (uInt) -1 : (uInt) n;
    m->strm.avail_in = chunk;
    do {
      m->strm.next_out = out;
      m->strm.avail_out = sizeof(out);
      if (deflate(&m->strm, Z_NO_FLUSH) != Z_OK)
        return -1;
      got = sizeof(out) - m->strm.avail_out;
      if (got > 0 && !hts_fwrite_exact(out, got, m->w->f))
        return -1;
    } while (m->strm.avail_out == 0);
    n -= chunk;
  }
  return 0;
}

static int member_end(member *m) {
  int rc = 0;
  if (m->active) {
    unsigned char out[8192];
    int zerr;
    m->strm.avail_in = 0;
    do {
      m->strm.next_out = out;
      m->strm.avail_out = sizeof(out);
      zerr = deflate(&m->strm, Z_FINISH);
      {
        size_t got = sizeof(out) - m->strm.avail_out;
        if (got > 0 && !hts_fwrite_exact(out, got, m->w->f))
          rc = -1;
      }
    } while (zerr == Z_OK);
    if (zerr != Z_STREAM_END)
      rc = -1;
    deflateEnd(&m->strm);
    m->active = 0;
  }
  return rc;
}

/* ---- SHA-1 + Base32 (digests are OpenSSL-only; omitted otherwise) ---- */

#if HTS_USEOPENSSL
/* Streaming SHA-1 over the block (all regions) and the payload (body only). */
typedef struct {
  EVP_MD_CTX *block;
  EVP_MD_CTX *payload;
} digester;

static void base32_20(const unsigned char in[20], char out[33]) {
  static const char a[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
  int i, o = 0;
  uint64_t buf = 0;
  int bits = 0;
  for (i = 0; i < 20; i++) {
    buf = (buf << 8) | in[i];
    bits += 8;
    while (bits >= 5) {
      bits -= 5;
      out[o++] = a[(buf >> bits) & 0x1F];
    }
  }
  out[o] = '\0'; /* 20 bytes => exactly 32 base32 chars, no padding */
}
#endif

/* Stream a block to a sink, where region 0 is the header and 1 the body. When
   http_section, the header (maybe empty) and its CRLF go first. The body is
   capped or zero-padded to body_len, so Content-Length always matches.
   Returns 0 on success. */
typedef int (*warc_sink)(void *ctx, int region, hts_span s);

/* see htswarc.h */
warc_body warc_body_mem(hts_span s) {
  warc_body b;

  b.p = s.p;
  b.len = s.len;
  b.path = NULL;
  return b;
}

/* Is there a body to read, in memory or on disk? */
static hts_boolean warc_body_has_source(warc_body b) {
  return b.p != NULL || b.path != NULL;
}

static int stream_body_pad(warc_sink sink, void *ctx, size_t remaining) {
  static const char zeros[4096] = {0};
  while (remaining > 0) {
    size_t chunk = (remaining < sizeof(zeros)) ? remaining : sizeof(zeros);
    if (sink(ctx, 1, hts_span_at(zeros, chunk)) != 0)
      return -1;
    remaining -= chunk;
  }
  return 0;
}

static int stream_block(int http_section, hts_span http_hdr, int has_body,
                        warc_body body, warc_sink sink, void *ctx) {
  if (http_section) {
    if (!hts_span_empty(http_hdr) && sink(ctx, 0, http_hdr) != 0)
      return -1;
    if (sink(ctx, 0, hts_span_of("\r\n")) != 0)
      return -1;
  }
  if (has_body) {
    if (body.p != NULL) {
      if (body.len > 0 && sink(ctx, 1, hts_span_at(body.p, body.len)) != 0)
        return -1;
    } else if (body.path != NULL) {
      char catbuff[CATBUFF_SIZE];
      size_t remaining = body.len;
      FILE *fp = FOPEN(fconv(catbuff, sizeof(catbuff), body.path), "rb");
      if (fp == NULL)
        return -1;
      while (remaining > 0) {
        char b[32768];
        size_t want = (remaining < sizeof(b)) ? remaining : sizeof(b);
        size_t nl = fread(b, 1, want, fp);
        if (nl == 0)
          break; /* short file: pad below so written == declared */
        if (sink(ctx, 1, hts_span_at(b, nl)) != 0) {
          fclose(fp);
          return -1;
        }
        remaining -= nl;
        if (nl < want)
          break;
      }
      fclose(fp);
      if (stream_body_pad(sink, ctx, remaining) != 0)
        return -1;
    }
  }
  return 0;
}

#if HTS_USEOPENSSL
static int digest_sink(void *ctx, int region, hts_span s) {
  digester *d = (digester *) ctx;
  if (d->block != NULL && EVP_DigestUpdate(d->block, s.p, s.len) != 1)
    return -1;
  if (region == 1 && d->payload != NULL &&
      EVP_DigestUpdate(d->payload, s.p, s.len) != 1)
    return -1;
  return 0;
}
#endif

static int write_sink(void *ctx, int region, hts_span s) {
  (void) region;
  return member_write((member *) ctx, s);
}

/* Base32 SHA-1 of a transaction payload (body only), for revisit dedup.
   Returns 1 and fills out[33] on success, 0 without OpenSSL or on error. */
static int payload_digest_b32(warc_body body, char out[33]) {
#if HTS_USEOPENSSL
  digester d;
  unsigned char md[EVP_MAX_MD_SIZE];
  unsigned int mdlen = 0;
  int ok;
  d.block = NULL;
  d.payload = EVP_MD_CTX_new();
  if (d.payload == NULL)
    return 0;
  if (EVP_DigestInit_ex(d.payload, EVP_sha1(), NULL) != 1) {
    EVP_MD_CTX_free(d.payload);
    return 0;
  }
  ok = stream_block(0, hts_span_at(NULL, 0), 1, body, digest_sink, &d) == 0 &&
       EVP_DigestFinal_ex(d.payload, md, &mdlen) == 1 && mdlen == 20;
  EVP_MD_CTX_free(d.payload);
  if (!ok)
    return 0;
  base32_20(md, out);
  return 1;
#else
  (void) body;
  (void) out;
  return 0;
#endif
}

/* ---- SHA-256 hex (WACZ digests; OpenSSL-only) ---- */

#if HTS_USEOPENSSL
static void md32_to_hex(const unsigned char md[32], char out[65]) {
  static const char hx[] = "0123456789abcdef";
  int i;
  for (i = 0; i < 32; i++) {
    out[i * 2] = hx[md[i] >> 4];
    out[i * 2 + 1] = hx[md[i] & 0x0F];
  }
  out[64] = '\0';
}

/* Lowercase-hex SHA-256 of s into out[65]. Returns 1 on success. */
static int sha256_hex_mem(hts_span s, char out[65]) {
  EVP_MD_CTX *c = EVP_MD_CTX_new();
  unsigned char md[EVP_MAX_MD_SIZE];
  unsigned int mdlen = 0;
  int ok;
  if (c == NULL)
    return 0;
  ok = EVP_DigestInit_ex(c, EVP_sha256(), NULL) == 1 &&
       (s.len == 0 || EVP_DigestUpdate(c, s.p, s.len) == 1) &&
       EVP_DigestFinal_ex(c, md, &mdlen) == 1 && mdlen == 32;
  EVP_MD_CTX_free(c);
  if (ok)
    md32_to_hex(md, out);
  return ok;
}

hts_boolean hts_sha256_hex_mem(hts_span s, hts_buf out) {
  if (out.size >= 65 && sha256_hex_mem(s, out.p))
    return HTS_TRUE;
  if (out.size != 0)
    out.p[0] = '\0';
  return HTS_FALSE;
}

hts_boolean hts_sha256_hex_file(const char *path, hts_buf out) {
  EVP_MD_CTX *c;
  FILE *fp;
  char catbuff[CATBUFF_SIZE];
  unsigned char md[EVP_MAX_MD_SIZE];
  unsigned int mdlen = 0;
  int ok;
  if (out.size < 65)
    return HTS_FALSE;
  fp = FOPEN(fconv(catbuff, sizeof(catbuff), path), "rb");
  if (fp == NULL)
    return 0;
  c = EVP_MD_CTX_new();
  if (c == NULL) {
    fclose(fp);
    return 0;
  }
  ok = EVP_DigestInit_ex(c, EVP_sha256(), NULL) == 1;
  while (ok) {
    unsigned char b[32768];
    size_t nl = fread(b, 1, sizeof(b), fp);
    if (nl > 0 && EVP_DigestUpdate(c, b, nl) != 1)
      ok = 0;
    if (nl < sizeof(b))
      break;
  }
  ok = ok && !ferror(fp) && EVP_DigestFinal_ex(c, md, &mdlen) == 1 &&
       mdlen == 32;
  EVP_MD_CTX_free(c);
  fclose(fp);
  if (ok)
    md32_to_hex(md, out.p);
  return ok ? HTS_TRUE : HTS_FALSE;
}
#endif

#if !HTS_USEOPENSSL
hts_boolean hts_sha256_hex_mem(hts_span s, hts_buf out) {
  (void) s;
  if (out.size != 0)
    out.p[0] = '\0';
  return HTS_FALSE;
}

hts_boolean hts_sha256_hex_file(const char *path, hts_buf out) {
  (void) path;
  if (out.size != 0)
    out.p[0] = '\0';
  return HTS_FALSE;
}
#endif

/* ---- misc record helpers ---- */

static void warc_fill_random(warc_writer *w, hts_buf b) {
  unsigned char *const u = (unsigned char *) b.p;
  size_t i;
#if HTS_USEOPENSSL
  if (b.size <= (size_t) 0x7fffffff && RAND_bytes(u, (int) b.size) == 1)
    return;
#endif
  for (i = 0; i < b.size; i++) {
    w->rng ^= w->rng << 13;
    w->rng ^= w->rng >> 7;
    w->rng ^= w->rng << 17;
    u[i] = (unsigned char) (w->rng >> 24);
  }
}

/* urn:uuid: v4-shaped record id (uniqueness within the run is what matters). */
static void warc_make_id(warc_writer *w, char out[64]) {
  char raw[16];
  unsigned char *const b = (unsigned char *) raw;
  w->counter++;
  warc_fill_random(w, HTS_BUF(raw));
  b[6] = (unsigned char) ((b[6] & 0x0F) | 0x40);
  b[8] = (unsigned char) ((b[8] & 0x3F) | 0x80);
  snprintf(out, 64,
           "<urn:uuid:%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-"
           "%02x%02x%02x%02x%02x%02x>",
           b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10],
           b[11], b[12], b[13], b[14], b[15]);
}

/* Build the normalized HTTP header block from raw resp_hdr into out (no
   trailing CRLF terminator). Always drops the hop-by-hop Transfer-Encoding.
   When set_cl>=0 (a body is stored), drops the original Content-Length and
   appends "Content-Length: <set_cl>" (the stored, coded length) while keeping
   every Content-Encoding line verbatim: a faithful archive of what the server
   sent. Returns 0. */
static int normalize_http_headers(const char *resp_hdr, long long set_cl,
                                  wbuf *out) {
  hts_span rest;
  hts_header_field f;
  int first = 1;
  if (resp_hdr == NULL)
    return -1;
  rest = hts_span_of(resp_hdr);
  while (hts_header_next(&rest, &f)) {
    if (first) {
      first = 0; /* status line: keep verbatim */
    } else if (hts_span_eq_ci(f.name, hts_span_of("Transfer-Encoding"))) {
      continue;
    } else if (set_cl >= 0 &&
               hts_span_eq_ci(f.name, hts_span_of("Content-Length"))) {
      continue;
    }
    if (wbuf_add_span(out, f.line) != 0 || wbuf_add(out, "\r\n", 2) != 0)
      return -1;
  }
  if (set_cl >= 0 && wbuf_printf(out, "Content-Length: %lld\r\n", set_cl) != 0)
    return -1;
  return 0;
}

/* ---- CDXJ index (--warc-cdx) ---- */

/* Duplicate the last path component (basename), or NULL on OOM. */
static char *path_basename_dup(const char *path) {
  const char *b = path, *p;
  for (p = path; *p != '\0'; p++)
    if (*p == '/' || *p == '\\')
      b = p + 1;
  return strdupt(b);
}

/* Append s, percent-encoding any byte that is not part of a well-formed UTF-8
   sequence, so the whole CDXJ line stays UTF-8. */
static int surt_add_utf8(wbuf *out, hts_span s) {
  size_t i = 0;
  while (i < s.len) {
    const unsigned char c = (unsigned char) s.p[i];
    size_t len = 1;
    if (c >= 0x80) {
      len = hts_readUTF8(hts_span_skip(s, i), NULL);
      if (len == 0) {
        if (wbuf_printf(out, "%%%02X", (unsigned) c) != 0)
          return -1;
        i++;
        continue;
      }
    }
    if (wbuf_add(out, s.p + i, len) != 0)
      return -1;
    i += len;
  }
  return 0;
}

/* SURT-canonicalize url into out (no newline): scheme and userinfo dropped,
   host lowercased with a leading www[digits] label stripped and the scheme
   default port removed, labels reversed and comma-joined then ')', path+query
   appended (case preserved, fragment dropped, invalid UTF-8 as %XX). IPv4 and
   [IPv6] literals keep their host form. A non-default port is kept as ":port"
   before the ')'. Returns 0 on success. */
static int surt_canon(const char *url, wbuf *out) {
  const char *host, *path_end;
  hts_span path;
  size_t url_len, hlen, i;
  int def_port = -1;
  int is_ipv6 = 0, is_ip = 0;
  char hostbuf[1024];
  hts_url_view v;

  if (url == NULL)
    return -1;

  url_len = strlen(url);
  (void) hts_url_view_parse(hts_span_at(url, url_len), &v);
  if (hts_span_eq_ci(v.scheme, hts_span_of("http")))
    def_port = 80;
  else if (hts_span_eq_ci(v.scheme, hts_span_of("https")))
    def_port = 443;
  host = v.host.p;
  hlen = v.host.len;
  is_ipv6 = hts_span_starts_with(v.host, hts_span_of("["));

  if (hlen >= sizeof(hostbuf))
    return -1;
  for (i = 0; i < hlen; i++)
    hostbuf[i] = (char) hts_tolower((unsigned char) host[i]);
  hostbuf[hlen] = '\0';

  if (!is_ipv6)
    is_ip = hts_host_is_ipv4(hts_span_at(hostbuf, hlen));

  if (!is_ipv6 && !is_ip && hlen >= 4 && hostbuf[0] == 'w' &&
      hostbuf[1] == 'w' && hostbuf[2] == 'w') {
    size_t k = 3;
    while (k < hlen && hostbuf[k] >= '0' && hostbuf[k] <= '9')
      k++;
    if (k < hlen && hostbuf[k] == '.') {
      memmove(hostbuf, hostbuf + k + 1, hlen - (k + 1));
      hlen -= k + 1;
      hostbuf[hlen] = '\0';
    }
  }

  if (is_ipv6 || is_ip) {
    if (wbuf_add(out, hostbuf, hlen) != 0)
      return -1;
  } else { /* reverse the dot-separated labels, comma-joined */
    long idx;
    size_t seg_end = hlen;
    int first = 1;
    for (idx = (long) hlen; idx >= 0; idx--) {
      if (idx == 0 || hostbuf[idx - 1] == '.') {
        size_t lstart = (size_t) idx;
        size_t llen = seg_end - lstart;
        if (llen > 0) {
          if (!first && wbuf_add(out, ",", 1) != 0)
            return -1;
          if (surt_add_utf8(out, hts_span_at(hostbuf + lstart, llen)) != 0)
            return -1;
          first = 0;
        }
        seg_end = (idx > 0) ? (size_t) (idx - 1) : 0;
      }
    }
  }

  if (!hts_span_empty(v.port)) { /* keep a non-default port */
    LLint pv;
    const hts_boolean is_default =
        hts_span_parse_llint(v.port, 0, 65535, &pv) && pv == def_port;

    if (!is_default && hts_span_is_digits(v.port) &&
        (wbuf_add(out, ":", 1) != 0 || wbuf_add_span(out, v.port) != 0))
      return -1;
  }

  if (wbuf_add(out, ")", 1) != 0)
    return -1;

  /* Copy the path and query verbatim, and stop before the fragment's '#'. */
  path_end = hts_span_present(v.fragment) ? v.fragment.p - 1 : url + url_len;
  path = hts_span_between(v.path.p, path_end);
  if (surt_add_utf8(out, path) != 0)
    return -1;
  return 0;
}

/* 14-digit YYYYMMDDhhmmss from a WARC-Date "YYYY-MM-DDThh:mm:ssZ" (digits
 * only). */
static void iso8601_to_cdx14(const char *iso, char out[15]) {
  int o = 0;
  const char *p;
  for (p = iso; *p != '\0' && o < 14; p++)
    if (*p >= '0' && *p <= '9')
      out[o++] = *p;
  while (o < 14)
    out[o++] = '0';
  out[14] = '\0';
}

/* Append s as a JSON string, see hts_json_string(). */
static int cdx_json_str(wbuf *b, const char *s) {
  String json = STRING_EMPTY;
  int ret;

  hts_json_string(&json, s);
  ret = wbuf_add(b, StringBuff(json), StringLength(json));
  StringFree(json);
  return ret;
}

/* see htswarc.h */
void warc_http_header_value(const char *hdr, const char *name, hts_buf out) {
  hts_span rest, n;
  hts_header_field f;
  if (out.size == 0)
    return;
  out.p[0] = '\0';
  if (hdr == NULL)
    return;
  rest = hts_span_of(hdr);
  n = hts_span_of(name);
  while (hts_header_next(&rest, &f)) {
    /* no blank before the colon, as the engine reads "Content-Type:" */
    if (hts_span_starts_with_ci(f.line, n) &&
        hts_span_starts_with(hts_span_skip(f.line, n.len), hts_span_of(":"))) {
      hts_span v = f.value;

      /* a header value from the wire: clip it */
      (void) !hts_buf_put_span_clip(out, hts_span_take_until(&v, "; \t"));
      return;
    }
  }
}

/* see htswarc.h */
char *warc_normalized_headers(const char *resp_hdr, long long set_cl) {
  wbuf b = EMPTY_TYPED_ARRAY;

  if (normalize_http_headers(resp_hdr, set_cl, &b) != 0 ||
      wbuf_add(&b, "", 1) != 0) {
    wbuf_free(&b);
    return NULL;
  }
  return TypedArrayElts(b);
}

/* Take ownership of a CDXJ line; frees it and returns -1 on OOM. */
static int cdx_lines_add(warc_writer *w, char *line) {
  if (!TypedArrayPush(w->cdx_lines, line)) {
    freet(line);
    return -1;
  }
  return 0;
}

/* Use PRIu64, because an `(unsigned long)` cast truncates on LLP64. */
hts_boolean warc_cdx_extent(hts_buf out, uint64_t length, uint64_t offset) {
  return hts_buf_printf(
      out, ", \"length\": \"%" PRIu64 "\", \"offset\": \"%" PRIu64 "\"", length,
      offset);
}

/* Build and stash one CDXJ line for a record. Best-effort: an OOM drops the
   line rather than failing the (already-written) record. */
static void warc_cdx_add(warc_writer *w, const char *target_uri,
                         const char *date_iso, const char *status,
                         const char *mime, const char *payload_digest,
                         uint64_t offset, uint64_t length) {
  wbuf line;
  char ts[15];
  memset(&line, 0, sizeof(line));
  iso8601_to_cdx14(date_iso, ts);
  if (surt_canon(target_uri, &line) != 0 ||
      wbuf_printf(&line, " %s {\"url\": ", ts) != 0 ||
      cdx_json_str(&line, target_uri) != 0)
    goto fail;
  if (mime != NULL && mime[0] != '\0' &&
      (wbuf_puts(&line, ", \"mime\": ") != 0 || cdx_json_str(&line, mime) != 0))
    goto fail;
  if (status != NULL && status[0] != '\0' &&
      (wbuf_puts(&line, ", \"status\": ") != 0 ||
       cdx_json_str(&line, status) != 0))
    goto fail;
  if (payload_digest != NULL && payload_digest[0] != '\0' &&
      wbuf_printf(&line, ", \"digest\": \"sha1:%s\"", payload_digest) != 0)
    goto fail;
  {
    char extent[WARC_CDX_EXTENT_SIZE];

    if (!warc_cdx_extent(HTS_BUF(extent), length, offset) ||
        wbuf_puts(&line, extent) != 0)
      goto fail;
  }
  if (w->cur_seg != NULL && (wbuf_puts(&line, ", \"filename\": ") != 0 ||
                             cdx_json_str(&line, w->cur_seg) != 0))
    goto fail;
  if (wbuf_puts(&line, "}") != 0 || wbuf_add(&line, "", 1) != 0) /* NUL */
    goto fail;
  if (cdx_lines_add(w, TypedArrayElts(line)) == 0)
    return; /* ownership transferred */
  return;   /* cdx_lines_add already freed on failure */
fail:
  wbuf_free(&line);
}

/* LC_ALL=C (unsigned byte) order over whole lines; the searchable key
   "<surt> <ts>" is the line prefix, so this yields sorted CDXJ. */
static int cdx_cmp(const void *a, const void *b) {
  const unsigned char *x = *(const unsigned char *const *) a;
  const unsigned char *y = *(const unsigned char *const *) b;
  while (*x != '\0' && *x == *y) {
    x++;
    y++;
  }
  return (int) *x - (int) *y;
}

/* Sort and write the accumulated CDXJ lines to <base>.cdx. */
static void warc_cdx_flush(warc_writer *w) {
  FILE *f;
  size_t i;
  int werr, cerr;
  if (!w->cdx_on || w->cdx_path == NULL)
    return;
  if (TypedArraySize(w->cdx_lines) == 0) {
    /* Stale only if an index is still on disk and this run wrote an archive
       over what it describes: opened covers the swap and the in-place run. */
    if (w->opened && fsize_utf8(w->cdx_path) > 0)
      hts_log_print(w->opt, LOG_ERROR,
                    "WARC: no record was indexed, %s was not rewritten",
                    w->cdx_path);
    return;
  }
  qsort(TypedArrayElts(w->cdx_lines), TypedArraySize(w->cdx_lines),
        sizeof(char *), cdx_cmp);
  f = hts_fopen_private(w->cdx_path, "wb");
  if (f == NULL) {
    hts_log_print(w->opt, LOG_ERROR | LOG_ERRNO,
                  "WARC: could not write the index %s", w->cdx_path);
    return;
  }
  for (i = 0; i < TypedArraySize(w->cdx_lines); i++) {
    fputs(TypedArrayNth(w->cdx_lines, i), f);
    fputc('\n', f);
  }
  werr = ferror(f) != 0;
  cerr = fclose(f) != 0;
  /* a write that already failed says more than fclose echoing it, and only
     fclose's errno is still fresh */
  if (werr)
    hts_log_print(w->opt, LOG_ERROR, "WARC: the index %s is incomplete",
                  w->cdx_path);
  else if (cerr)
    hts_log_print(w->opt, LOG_ERROR | LOG_ERRNO,
                  "WARC: could not write the index %s", w->cdx_path);
}

/* ---- WACZ pages + packaging (--wacz) ---- */

/* Record one pages.jsonl line for a top-level 200 text/html capture. First
   page also seeds datapackage mainPageUrl/mainPageDate. Best-effort. */
static void warc_page_add(warc_writer *w, const char *url, const char *date) {
  wbuf line;
  memset(&line, 0, sizeof(line));
  if (wbuf_printf(&line, "{\"id\": \"p%llu\", \"url\": ",
                  (unsigned long long) TypedArraySize(w->page_lines)) != 0 ||
      cdx_json_str(&line, url) != 0 || wbuf_puts(&line, ", \"ts\": ") != 0 ||
      cdx_json_str(&line, date) != 0 || wbuf_puts(&line, "}") != 0 ||
      wbuf_add(&line, "", 1) != 0) {
    wbuf_free(&line);
    return;
  }
  if (!TypedArrayPush(w->page_lines, TypedArrayElts(line))) {
    wbuf_free(&line);
    return;
  }
  if (w->main_url == NULL) {
    w->main_url = strdupt(url);
    w->main_date = strdupt(date);
  }
}

#if HTS_USEOPENSSL
/* WACZ requires every ZIP entry stored, not deflated (spec 1.1.1). */
static int wacz_open_store(zipFile zf, const char *name) {
  zip_fileinfo zi;
  memset(&zi, 0, sizeof(zi));
  return zipOpenNewFileInZip(zf, name, &zi, NULL, 0, NULL, 0, NULL, 0 /*store*/,
                             0 /*level*/);
}

static int wacz_write_bytes(zipFile zf, hts_span s) {
  while (s.len > 0) {
    unsigned chunk = (s.len > 0x40000000u) ? 0x40000000u : (unsigned) s.len;
    if (zipWriteInFileInZip(zf, s.p, chunk) != ZIP_OK)
      return -1;
    s = hts_span_skip(s, chunk);
  }
  return 0;
}

/* Append one datapackage resource object; comma-prefixed unless first. */
static int wacz_resource_add(wbuf *res, int first, const char *name,
                             const char *path, const char *hex,
                             uint64_t bytes) {
  if (!first && wbuf_puts(res, ", ") != 0)
    return -1;
  if (wbuf_puts(res, "{\"name\": ") != 0 || cdx_json_str(res, name) != 0 ||
      wbuf_puts(res, ", \"path\": ") != 0 || cdx_json_str(res, path) != 0 ||
      wbuf_printf(res, ", \"hash\": \"sha256:%s\", \"bytes\": %llu}", hex,
                  (unsigned long long) bytes) != 0)
    return -1;
  return 0;
}

/* Store an on-disk file as zipname, hash it, and list it in res. */
static int wacz_add_disk(zipFile zf, const char *zipname, const char *diskpath,
                         const char *resname, wbuf *res, int first) {
  char hex[65];
  char catbuff[CATBUFF_SIZE];
  FILE *fp;
  uint64_t bytes = 0;
  int rc = -1;
  if (!hts_sha256_hex_file(diskpath, HTS_BUF(hex)))
    return -1;
  if (wacz_open_store(zf, zipname) != ZIP_OK)
    return -1;
  fp = FOPEN(fconv(catbuff, sizeof(catbuff), diskpath), "rb");
  if (fp != NULL) {
    rc = 0;
    for (;;) {
      char b[32768];
      size_t nl = fread(b, 1, sizeof(b), fp);
      if (nl > 0 && wacz_write_bytes(zf, hts_span_at(b, nl)) != 0) {
        rc = -1;
        break;
      }
      bytes += nl;
      if (nl < sizeof(b)) {
        if (ferror(fp))
          rc = -1;
        break;
      }
    }
    fclose(fp);
  }
  if (zipCloseFileInZip(zf) != ZIP_OK)
    rc = -1;
  if (rc == 0)
    rc = wacz_resource_add(res, first, resname, zipname, hex, bytes);
  return rc;
}

/* Store in-memory bytes as zipname; when res != NULL, hash and list them. */
static int wacz_add_mem(zipFile zf, const char *zipname, hts_span data,
                        const char *resname, wbuf *res, int first) {
  char hex[65];
  if (res != NULL && !sha256_hex_mem(data, hex))
    return -1;
  if (wacz_open_store(zf, zipname) != ZIP_OK)
    return -1;
  if (wacz_write_bytes(zf, data) != 0) {
    zipCloseFileInZip(zf);
    return -1;
  }
  if (zipCloseFileInZip(zf) != ZIP_OK)
    return -1;
  if (res != NULL)
    return wacz_resource_add(res, first, resname, zipname, hex, data.len);
  return 0;
}

/* Package the segment(s) + .cdx + a generated pages.jsonl into <base>.wacz at
   crawl end (the archive file(s) and .cdx are already closed on disk). */
static void warc_wacz_package(warc_writer *w) {
  char waczpath[HTS_URLMAXSIZE * 2];
  char tmppath[HTS_URLMAXSIZE * 2];
  char segpath[HTS_URLMAXSIZE * 2];
  char catbuff[CATBUFF_SIZE];
  zipFile zf;
  wbuf pages, resources, dp, digest;
  char *seg_name;
  char dp_hex[65];
  char created[32];
  unsigned s, nseg;
  int err = 0, first = 1;
  size_t i;

  if (w->base_path == NULL || w->cdx_path == NULL)
    return;
  snprintf(waczpath, sizeof(waczpath), "%s.wacz", w->base_path);
  snprintf(tmppath, sizeof(tmppath), "%s.wacz.tmp", w->base_path);
  /* Build into a temp; only full success replaces <base>.wacz, so a zero-record
     re-run can't destroy a good archive (#522). */
  /* the zip library reopens this file and keeps its owner-only mode */
  zf = NULL;
  {
    FILE *const pre = hts_fopen_private(tmppath, "wb");

    if (pre != NULL) {
      fclose(pre);
      zf = hts_zipOpen_utf8(fconv(catbuff, sizeof(catbuff), tmppath), 0);
      if (zf == NULL)
        (void) UNLINK(tmppath);
    }
  }
  if (zf == NULL) {
    hts_log_print(w->opt, LOG_WARNING, "WACZ: could not create %s", tmppath);
    return;
  }
  memset(&resources, 0, sizeof(resources));

  /* archive/<name>.warc.gz for every segment (single file, or 0..seg). */
  nseg = (w->max_size > 0) ? w->seg + 1 : 1;
  for (s = 0; s < nseg && !err; s++) {
    char zipname[HTS_URLMAXSIZE];
    if (w->max_size > 0)
      snprintf(segpath, sizeof(segpath), "%s-%05u%s", w->base_path, s,
               w->base_ext);
    else
      strlcpybuff(segpath, w->arc_path != NULL ? w->arc_path : w->base_path,
                  sizeof(segpath));
    seg_name = path_basename_dup(segpath);
    if (seg_name == NULL) {
      err = 1;
      break;
    }
    snprintf(zipname, sizeof(zipname), "archive/%s", seg_name);
    if (wacz_add_disk(zf, zipname, segpath, seg_name, &resources, first) != 0)
      err = 1;
    freet(seg_name);
    first = 0;
  }

  /* indexes/index.cdx */
  if (!err && wacz_add_disk(zf, "indexes/index.cdx", w->cdx_path, "index.cdx",
                            &resources, first) != 0)
    err = 1;
  first = 0;

  /* pages/pages.jsonl: header line + one line per captured page. */
  memset(&pages, 0, sizeof(pages));
  if (!err &&
      wbuf_puts(&pages, "{\"format\": \"json-pages-1.0\", \"id\": \"pages\", "
                        "\"title\": \"All Pages\"}\n") != 0)
    err = 1;
  for (i = 0; i < TypedArraySize(w->page_lines) && !err; i++)
    if (wbuf_puts(&pages, TypedArrayNth(w->page_lines, i)) != 0 ||
        wbuf_add(&pages, "\n", 1) != 0)
      err = 1;
  if (!err && wacz_add_mem(zf, "pages/pages.jsonl", wbuf_span(&pages),
                           "pages.jsonl", &resources, first) != 0)
    err = 1;
  wbuf_free(&pages);

  /* datapackage.json listing every stored file with its sha256 + size. */
  hts_now_iso8601(created);
  memset(&dp, 0, sizeof(dp));
  if (!err &&
      (wbuf_printf(&dp,
                   "{\"profile\": \"data-package\", \"wacz_version\": "
                   "\"1.1.1\", \"software\": \"HTTrack/%s\", \"created\": ",
                   HTTRACK_VERSION) != 0 ||
       cdx_json_str(&dp, created) != 0))
    err = 1;
  if (!err && w->main_url != NULL &&
      (wbuf_puts(&dp, ", \"mainPageUrl\": ") != 0 ||
       cdx_json_str(&dp, w->main_url) != 0 ||
       wbuf_puts(&dp, ", \"mainPageDate\": ") != 0 ||
       cdx_json_str(&dp, w->main_date != NULL ? w->main_date : created) != 0))
    err = 1;
  if (!err && (wbuf_puts(&dp, ", \"resources\": [") != 0 ||
               wbuf_add_span(&dp, wbuf_span(&resources)) != 0 ||
               wbuf_puts(&dp, "]}") != 0))
    err = 1;
  if (!err &&
      wacz_add_mem(zf, "datapackage.json", wbuf_span(&dp), NULL, NULL, 0) != 0)
    err = 1;

  /* datapackage-digest.json chains the integrity of datapackage.json. */
  memset(&digest, 0, sizeof(digest));
  if (!err && sha256_hex_mem(wbuf_span(&dp), dp_hex)) {
    if (wbuf_printf(&digest,
                    "{\"path\": \"datapackage.json\", \"hash\": \"sha256:%s\"}",
                    dp_hex) != 0 ||
        wacz_add_mem(zf, "datapackage-digest.json", wbuf_span(&digest), NULL,
                     NULL, 0) != 0)
      err = 1;
  } else {
    err = 1;
  }
  wbuf_free(&digest);
  wbuf_free(&dp);
  wbuf_free(&resources);

  if (zipClose(zf, NULL) != ZIP_OK && !err) {
    err = 1;
    hts_log_print(w->opt, LOG_ERROR | LOG_ERRNO, "WACZ: could not write %s",
                  tmppath);
  }
  if (err) {
    (void) UNLINK(fconv(catbuff, sizeof(catbuff), tmppath));
    hts_log_print(w->opt, LOG_WARNING,
                  "WACZ: packaging failed, kept existing %s untouched",
                  waczpath);
  } else if (!hts_rename_over(w->opt, tmppath, waczpath)) {
    (void) UNLINK(fconv(catbuff, sizeof(catbuff), tmppath));
    hts_log_print(w->opt, LOG_WARNING | LOG_ERRNO,
                  "WACZ: could not finalize %s", waczpath);
  }
}
#endif

/* Close the current segment and open the next; writes its warcinfo. */
static int warc_rotate(warc_writer *w);

/* One WARC record for warc_emit. NULL omits any field, and "" also omits all
   but content_type, profile and truncated, which then write an empty header. */
typedef struct {
  const char *type;
  const char *content_type;
  /* optional WARC-* header fields */
  const char *target_uri;
  const char *ip;
  const char *concurrent_to;
  const char *refers_uri;
  const char *refers_date;
  const char *profile;
  const char *payload_digest;
  const char *truncated; /* a WARC-Truncated reason */
  /* CDXJ and WACZ index fields, never written into the record */
  const char *cdx_status;
  const char *cdx_mime;
  /* the block: http_hdr (maybe empty) and a CRLF when http_section, then body
     when has_body */
  hts_boolean http_section;
  hts_span http_hdr;
  hts_boolean has_body;
  warc_body body;
} warc_record;

static int stream_record(const warc_record *rec, warc_sink sink, void *ctx) {
  return stream_block(rec->http_section, rec->http_hdr, rec->has_body,
                      rec->body, sink, ctx);
}

/* Emit one full WARC record. block_len is counted the way stream_block emits,
   and out_id (may be NULL) receives the record id. */
static int warc_emit(warc_writer *w, const warc_record *rec, char out_id[64]) {
  wbuf hdr;
  member m;
  char id[64], date[32];
  size_t sep = rec->http_section ? 2 : 0;
  size_t payload = rec->has_body ? rec->body.len : 0;
  size_t block_len;
  int rc = -1;
#if HTS_USEOPENSSL
  digester d;
  unsigned char md[EVP_MAX_MD_SIZE];
  unsigned int mdlen = 0;
  char block_b32[33];
  int have_block_digest = 0;
#endif

  /* Rotate to the next segment before this record when the current one is full;
     never split a record, and never rotate a warcinfo (it opens a segment). */
  if (w->max_size > 0 && w->seg_base != NULL && w->offset >= w->max_size &&
      strcmp(rec->type, "warcinfo") != 0) {
    if (warc_rotate(w) != 0) {
      w->failed = HTS_TRUE;
      return -1;
    }
  }

  /* F4: overflow-safe block length; http_hdr.len+sep is provably small. */
  if (payload > (size_t) -1 - rec->http_hdr.len - sep) {
    w->failed = HTS_TRUE;
    return -1;
  }
  block_len = rec->http_hdr.len + sep + payload;

  memset(&hdr, 0, sizeof(hdr));
  warc_make_id(w, id);
  hts_now_iso8601(date);

#if HTS_USEOPENSSL
  /* Block digest over the whole block, in one streaming pass. */
  d.block = EVP_MD_CTX_new();
  d.payload = NULL;
  if (d.block != NULL && EVP_DigestInit_ex(d.block, EVP_sha1(), NULL) == 1 &&
      stream_record(rec, digest_sink, &d) == 0 &&
      EVP_DigestFinal_ex(d.block, md, &mdlen) == 1 && mdlen == 20) {
    base32_20(md, block_b32);
    have_block_digest = 1;
  }
  if (d.block != NULL)
    EVP_MD_CTX_free(d.block);
#endif

  if (wbuf_puts(&hdr, "WARC/1.1\r\n") != 0 ||
      wbuf_printf(&hdr, "WARC-Type: %s\r\n", rec->type) != 0 ||
      wbuf_printf(&hdr, "WARC-Record-ID: %s\r\n", id) != 0 ||
      wbuf_printf(&hdr, "WARC-Date: %s\r\n", date) != 0)
    goto done;
  if (rec->content_type != NULL &&
      wbuf_printf(&hdr, "Content-Type: %s\r\n", rec->content_type) != 0)
    goto done;
  if (wbuf_printf(&hdr, "Content-Length: %llu\r\n",
                  (unsigned long long) block_len) != 0)
    goto done;
  if (w->info_id[0] != '\0' && strcmp(rec->type, "warcinfo") != 0 &&
      wbuf_printf(&hdr, "WARC-Warcinfo-ID: %s\r\n", w->info_id) != 0)
    goto done;
  if (rec->target_uri != NULL && rec->target_uri[0] != '\0' &&
      wbuf_printf(&hdr, "WARC-Target-URI: %s\r\n", rec->target_uri) != 0)
    goto done;
  if (rec->ip != NULL && rec->ip[0] != '\0' &&
      wbuf_printf(&hdr, "WARC-IP-Address: %s\r\n", rec->ip) != 0)
    goto done;
  if (rec->concurrent_to != NULL && rec->concurrent_to[0] != '\0' &&
      wbuf_printf(&hdr, "WARC-Concurrent-To: %s\r\n", rec->concurrent_to) != 0)
    goto done;
  if (rec->profile != NULL &&
      wbuf_printf(&hdr, "WARC-Profile: %s\r\n", rec->profile) != 0)
    goto done;
  if (rec->refers_uri != NULL && rec->refers_uri[0] != '\0' &&
      wbuf_printf(&hdr, "WARC-Refers-To-Target-URI: %s\r\n", rec->refers_uri) !=
          0)
    goto done;
  if (rec->refers_date != NULL && rec->refers_date[0] != '\0' &&
      wbuf_printf(&hdr, "WARC-Refers-To-Date: %s\r\n", rec->refers_date) != 0)
    goto done;
#if HTS_USEOPENSSL
  if (have_block_digest &&
      wbuf_printf(&hdr, "WARC-Block-Digest: sha1:%s\r\n", block_b32) != 0)
    goto done;
#endif
  if (rec->payload_digest != NULL && rec->payload_digest[0] != '\0' &&
      wbuf_printf(&hdr, "WARC-Payload-Digest: sha1:%s\r\n",
                  rec->payload_digest) != 0)
    goto done;
  if (rec->truncated != NULL &&
      wbuf_printf(&hdr, "WARC-Truncated: %s\r\n", rec->truncated) != 0)
    goto done;
  if (wbuf_puts(&hdr, "\r\n") != 0)
    goto done;

  if (member_begin(&m, w) != 0)
    goto done;
  { /* member start (before writing): CDXJ offset for this record */
    uint64_t rec_offset = w->offset;
    if (member_write(&m, wbuf_span(&hdr)) != 0 ||
        stream_record(rec, write_sink, &m) != 0 ||
        member_write(&m, hts_span_of("\r\n\r\n")) != 0) {
      member_end(&m);
      goto done;
    }
    if (member_end(&m) != 0)
      goto done;

    w->offset = warc_stream_offset(w->f, w->offset);
    /* Index response/revisit/resource records only (not warcinfo/request). */
    if (w->cdx_on && rec->target_uri != NULL && rec->target_uri[0] != '\0' &&
        (strcmp(rec->type, "response") == 0 ||
         strcmp(rec->type, "revisit") == 0 ||
         strcmp(rec->type, "resource") == 0))
      warc_cdx_add(w, rec->target_uri, date, rec->cdx_status, rec->cdx_mime,
                   rec->payload_digest, rec_offset, w->offset - rec_offset);
    /* WACZ pages: top-level 200 text/html captures. */
    if (w->wacz_on && rec->target_uri != NULL && rec->target_uri[0] != '\0' &&
        strcmp(rec->type, "response") == 0 && rec->cdx_status != NULL &&
        strcmp(rec->cdx_status, "200") == 0 && rec->cdx_mime != NULL &&
        hts_strncasecmp(rec->cdx_mime, "text/html", 9) == 0)
      warc_page_add(w, rec->target_uri, date);
  }
  if (out_id != NULL)
    strlcpybuff(out_id, id, 64);
  rc = 0;
done:
  wbuf_free(&hdr);
  if (rc != 0)
    w->failed = HTS_TRUE; /* a truncated run must not replace a whole one */
  return rc;
}

/* Return the byte offset of f for the CDXJ index and the rotation cap, or
   `current` on failure. It uses ftello, because long is 32-bit on Windows. */
uint64_t warc_stream_offset(FILE *f, uint64_t current) {
  const LLint pos = ftello(f);

  /* ftell/long would compile here and cap at 2GB on LLP64 and 32-bit hosts */
  HTS_STATIC_ASSERT(sizeof(pos) >= 8 && sizeof(ftello(f)) >= 8,
                    warc_tell_is_64bit);
  return pos >= 0 ? (uint64_t) pos : current;
}

/* ---- segment rotation (--warc-max-size) ---- */

/* Path to open for the segment whose final path is `final`: that path itself,
   or a sibling temp while a previous archive must survive until close. */
static const char *warc_open_path(warc_writer *w, const char *final,
                                  hts_buf buf) {
  if (!w->protect_prev)
    return final;
  hts_buf_printf_clip(buf, "%s" WARC_TMP_SUFFIX, final);
  return buf.p;
}

/* Emit the warcinfo that heads a segment; sets w->info_id for its records. */
static int warc_write_warcinfo_record(warc_writer *w) {
  const warc_record rec = {
      .type = "warcinfo",
      .content_type = "application/warc-fields",
      .has_body = HTS_TRUE,
      .body = warc_body_mem(hts_span_at(
          w->info_fields, w->info_fields != NULL ? strlen(w->info_fields) : 0)),
  };

  w->info_id[0] = '\0'; /* warcinfo itself carries no WARC-Warcinfo-ID */
  return warc_emit(w, &rec, w->info_id);
}

/* Final path of segment s (the run's only archive when rotation is off). */
static const char *warc_seg_path(warc_writer *w, unsigned s, hts_buf buf) {
  if (w->max_size == 0)
    return w->arc_path;
  hts_buf_printf_clip(buf, "%s-%05u%s", w->seg_base, s, w->seg_ext);
  return buf.p;
}

static int warc_rotate(warc_writer *w) {
  char namebuf[HTS_URLMAXSIZE * 2];
  char openbuf[HTS_URLMAXSIZE * 2 + sizeof(WARC_TMP_SUFFIX)];
  const unsigned next = w->seg + 1;
  FILE *f;
  snprintf(namebuf, sizeof(namebuf), "%s-%05u%s", w->seg_base, next,
           w->seg_ext);
  /* flush first, so a lost tail leaves no empty segment behind */
  if (w->f != NULL && fflush(w->f) != 0) {
    char segbuf[HTS_URLMAXSIZE * 2];
    hts_log_print(w->opt, LOG_ERROR | LOG_ERRNO,
                  "WARC: could not finish writing %s",
                  warc_seg_path(w, w->seg, HTS_BUF(segbuf)));
    w->reported = HTS_TRUE;
    return -1;
  }
  /* Open before advancing: w->seg must only ever name a segment that exists,
     or close-time packaging and swapping would work on a missing file. */
  f = hts_fopen_private(warc_open_path(w, namebuf, HTS_BUF(openbuf)), "wb");
  if (f == NULL)
    return -1;
  if (w->f != NULL)
    (void) fclose(w->f); /* flushed above */
  w->f = f;
  w->seg = next;
  w->offset = 0;
  if (w->cdx_on) {
    freet(w->cur_seg);
    w->cur_seg = path_basename_dup(namebuf);
  }
  return warc_write_warcinfo_record(w);
}

/* ---- request stash (engine hooks) ---- */

void warc_stash_request(htsblk *r, const char *reqhdr) {
  if (r == NULL)
    return;
  freet(r->warc_reqhdr);
  if (reqhdr != NULL)
    r->warc_reqhdr = strdupt(reqhdr);
}

void warc_stash_response(htsblk *r, const char *resphdr) {
  if (r == NULL)
    return;
  freet(r->warc_resphdr);
  if (resphdr != NULL)
    r->warc_resphdr = strdupt(resphdr);
}

void warc_free_request(htsblk *r) {
  if (r != NULL) {
    freet(r->warc_reqhdr);
    freet(r->warc_resphdr);
    if (r->warc_rawpath != NULL) {
      (void) UNLINK(r->warc_rawpath); /* owns the verbatim spool file */
      back_tmpdir_drop(r->warc_rawpath);
      freet(r->warc_rawpath);
      r->warc_rawpath = NULL;
    }
  }
}

void warc_move_request(htsblk *src, htsblk *dst) {
  if (src == NULL || dst == NULL || src == dst)
    return;
  freet(dst->warc_reqhdr);
  freet(dst->warc_resphdr);
  dst->warc_reqhdr = src->warc_reqhdr;
  dst->warc_resphdr = src->warc_resphdr;
  src->warc_reqhdr = NULL;
  src->warc_resphdr = NULL;
}

void warc_adopt_rawspool(htsblk *r, const char *tmpfile_path) {
  if (r != NULL) {
    LLint rawsize;
    freet(r->warc_rawpath);
    r->warc_rawpath = NULL;
    r->warc_rawsize = 0;
    if (strnotempty(tmpfile_path) && (rawsize = fsize_utf8(tmpfile_path)) > 0 &&
        (r->warc_rawpath = strdupt(tmpfile_path)) != NULL) {
      r->warc_rawsize = rawsize;
    }
  }
}

/* ---- open / close ---- */

/* Refuse an archive name that does not fit under the output directory. */
static warc_writer *warc_path_too_long(httrackp *opt, const char *name) {
  hts_log_print(opt, LOG_ERROR, "WARC archive path too long: %s%s",
                StringBuff(opt->path_html), name);
  return NULL;
}

warc_writer *warc_open(httrackp *opt, const char *path) {
  warc_writer *w;
  char namebuf[HTS_URLMAXSIZE * 2];
  char openbuf[HTS_URLMAXSIZE * 2 + sizeof(WARC_TMP_SUFFIX)];
  char catbuff[CATBUFF_SIZE];
  wbuf info;
  const char *robots;
  size_t plen;

  if (path == NULL)
    return NULL;

  /* --warc with no name: <output>/httrack-<timestamp>.warc.gz */
  if (strcmp(path, WARC_AUTONAME) == 0) {
    char ts[32];
    time_t t = time(NULL);
    struct tm tmv;
    if (!hts_gmtime(t, &tmv))
      memset(&tmv, 0, sizeof(tmv));
    strftime(ts, sizeof(ts), "%Y%m%d%H%M%S", &tmv);
    snprintf(catbuff, sizeof(catbuff), "httrack-%s.warc.gz", ts);
    if (!hts_fpath_join(HTS_BUF(namebuf), StringBuff(opt->path_html), catbuff))
      return warc_path_too_long(opt, catbuff);
    path = namebuf;
  } else {
    /* --warc-file NAME: append .warc.gz unless already a .warc/.warc.gz name;
       place bare basenames under the output directory (like the auto name). */
    size_t l = strlen(path);
    int has_warc = (l >= 5 && hts_strcasecmp(path + l - 5, ".warc") == 0);
    int has_gz = (l >= 3 && hts_strcasecmp(path + l - 3, ".gz") == 0);
    char named[HTS_URLMAXSIZE];
    if (has_warc || has_gz)
      strlcpybuff(named, path, sizeof(named));
    else
      snprintf(named, sizeof(named), "%s.warc.gz", path);
    if (strchr(named, '/') == NULL && strchr(named, '\\') == NULL) {
      if (!hts_fpath_join(HTS_BUF(namebuf), StringBuff(opt->path_html), named))
        return warc_path_too_long(opt, named);
      path = namebuf;
    } else {
      strlcpybuff(namebuf, named, sizeof(namebuf));
      path = namebuf;
    }
  }

  w = calloct(1, sizeof(*w));
  if (w == NULL)
    return NULL;
  w->opt = opt;
  plen = strlen(path);
  w->gz = (plen >= 3 && hts_strcasecmp(path + plen - 3, ".gz") == 0);
  w->rng = (uint64_t) time(NULL) ^ ((uint64_t) (uintptr_t) w << 16) ^
           0x9e3779b97f4a7c15ULL;
  w->seen = coucal_new(0);
  if (w->seen != NULL)
    coucal_value_is_malloc(w->seen, 1);
  w->max_size = (opt->warc_max_size > 0) ? (uint64_t) opt->warc_max_size : 0;

  /* Build the warcinfo body once; each segment re-emits it. */
  robots = (opt->robots == HTS_ROBOTS_NEVER) ? "ignore" : "obey";
  memset(&info, 0, sizeof(info));
  if (wbuf_printf(&info,
                  "software: HTTrack/%s (+https://www.httrack.com/)\r\n"
                  "format: WARC file version 1.1\r\n"
                  "conformsTo: http://iipc.github.io/warc-specifications/"
                  "specifications/warc-format/warc-1.1/\r\n"
                  "robots: %s\r\n",
                  HTTRACK_VERSION, robots) != 0 ||
      (StringNotEmpty(opt->path_html) &&
       wbuf_printf(&info, "isPartOf: %s\r\n", StringBuff(opt->path_html)) !=
           0) ||
      wbuf_add(&info, "", 1) != 0) { /* NUL-terminate for info_fields */
    wbuf_free(&info);
    warc_close(w);
    return NULL;
  }
  w->info_fields = strdupt(TypedArrayElts(info));
  wbuf_free(&info);
  if (w->info_fields == NULL) {
    warc_close(w);
    return NULL;
  }

  /* --warc-cdx: <base>.cdx next to the resolved archive path (pre-rotation). */
  if (opt->warc_cdx) {
    size_t l = strlen(path);
    size_t baselen = l;
    if (l >= 8 && hts_strcasecmp(path + l - 8, ".warc.gz") == 0) {
      baselen = l - 8;
      w->base_ext = ".warc.gz";
    } else if (l >= 5 && hts_strcasecmp(path + l - 5, ".warc") == 0) {
      baselen = l - 5;
      w->base_ext = ".warc";
    } else {
      w->base_ext = w->gz ? ".warc.gz" : ".warc";
    }
    w->cdx_on = 1;
    w->cdx_path = malloct(baselen + 5); /* ".cdx" + NUL */
    w->base_path = malloct(baselen + 1);
    if (w->cdx_path == NULL || w->base_path == NULL) {
      warc_close(w);
      return NULL;
    }
    memcpy(w->cdx_path, path, baselen);
    memcpy(w->cdx_path + baselen, ".cdx", 5);
    memcpy(w->base_path, path, baselen);
    w->base_path[baselen] = '\0';
  }

  /* --wacz packages archive+cdx+pages at close; SHA-256 needs OpenSSL. */
  if (opt->warc_wacz) {
#if HTS_USEOPENSSL
    w->wacz_on = 1;
#else
    hts_log_print(opt, LOG_WARNING,
                  "WACZ requires an OpenSSL-enabled build for SHA-256 digests; "
                  "--wacz disabled (WARC and CDXJ still written)");
#endif
  }

  /* Rotation on: the first segment is <base>-00000<ext> (wget-style); split the
     resolved path into base + suffix so later segments reuse the base. */
  if (w->max_size > 0) {
    size_t l = strlen(path);
    size_t baselen;
    if (l >= 8 && hts_strcasecmp(path + l - 8, ".warc.gz") == 0) {
      baselen = l - 8;
      w->seg_ext = ".warc.gz";
    } else if (l >= 5 && hts_strcasecmp(path + l - 5, ".warc") == 0) {
      baselen = l - 5;
      w->seg_ext = ".warc";
    } else {
      baselen = l;
      w->seg_ext = w->gz ? ".warc.gz" : ".warc";
    }
    w->seg_base = malloct(baselen + 1);
    if (w->seg_base == NULL) {
      warc_close(w);
      return NULL;
    }
    memcpy(w->seg_base, path, baselen);
    w->seg_base[baselen] = '\0';
    w->seg = 0;
    snprintf(namebuf, sizeof(namebuf), "%s-%05u%s", w->seg_base, w->seg,
             w->seg_ext);
    path = namebuf;
  }

  if (w->max_size == 0 && (w->arc_path = strdupt(path)) == NULL) {
    warc_close(w);
    return NULL;
  }
  /* Set only once arc_path is recorded, so a half-built writer never swaps. */
  w->protect_prev = fsize_utf8(path) > 0 ? HTS_TRUE : HTS_FALSE;
  /* the archive keeps Cookie and Authorization headers: owner-only */
  w->f = hts_fopen_private(warc_open_path(w, path, HTS_BUF(openbuf)), "wb");
  if (w->f == NULL) {
    warc_close(w);
    return NULL;
  }
  if (w->cdx_on)
    w->cur_seg = path_basename_dup(path);

  if (warc_write_warcinfo_record(w) != 0) {
    warc_close(w);
    return NULL;
  }
  w->opened = HTS_TRUE;
  return w;
}

/* Swap this run's archive into place, unless it only holds revisits naming
   bodies the previous archive still has and this one does not (#759).
   HTS_FALSE: the previous archive was kept, so leave its .cdx and .wacz too. */
static hts_boolean warc_commit(warc_writer *w) {
  char finalbuf[HTS_URLMAXSIZE * 2];
  char tmpbuf[HTS_URLMAXSIZE * 2 + sizeof(WARC_TMP_SUFFIX)];
  char catbuff[CATBUFF_SIZE];
  const unsigned nseg = (w->max_size > 0) ? w->seg + 1 : 1;
  hts_boolean swap;
  unsigned s;

  if (!w->protect_prev) {
    /* written in place: index or package only a whole archive */
    if (w->reported && (w->cdx_on || w->wacz_on))
      hts_log_print(w->opt, LOG_WARNING,
                    "WARC: wrote no index or package for the incomplete %s",
                    warc_seg_path(w, 0, HTS_BUF(finalbuf)));
    return !w->reported;
  }

  /* Require every temp before renaming any, because a swap stopping halfway
     would mix this run's segments with the previous one's. */
  swap = w->opened && !w->failed && w->unbacked_revisits == 0;
  for (s = 0; s < nseg && swap; s++) {
    snprintf(tmpbuf, sizeof(tmpbuf), "%s" WARC_TMP_SUFFIX,
             warc_seg_path(w, s, HTS_BUF(finalbuf)));
    swap = fsize_utf8(tmpbuf) > 0;
  }

  if (swap) {
    for (s = 0; s < nseg; s++) {
      const char *final = warc_seg_path(w, s, HTS_BUF(finalbuf));
      snprintf(tmpbuf, sizeof(tmpbuf), "%s" WARC_TMP_SUFFIX, final);
      if (!hts_rename_over(w->opt, tmpbuf, final)) {
        hts_log_print(w->opt, LOG_ERROR | LOG_ERRNO,
                      "WARC: could not replace %s", final);
        return HTS_FALSE;
      }
    }
    return HTS_TRUE;
  }

  for (s = 0; s < nseg; s++) {
    snprintf(tmpbuf, sizeof(tmpbuf), "%s" WARC_TMP_SUFFIX,
             warc_seg_path(w, s, HTS_BUF(finalbuf)));
    (void) UNLINK(fconv(catbuff, sizeof(catbuff), tmpbuf));
  }
  if (w->unbacked_revisits > 0)
    hts_log_print(
        w->opt, LOG_ERROR,
        "WARC: this pass revisited %llu URL(s) without re-downloading them, so "
        "this archive doesn't hold their current content; kept the previous %s "
        "(re-run with -C0, or --warc-file with a name of its own)",
        (unsigned long long) w->unbacked_revisits,
        warc_seg_path(w, 0, HTS_BUF(finalbuf)));
  return HTS_FALSE;
}

/* Close the open segment, where its last buffered records reach the disk. */
static void warc_close_file(warc_writer *w) {
  if (w->f != NULL && fclose(w->f) != 0 && !w->failed) {
    char buf[HTS_URLMAXSIZE * 2];
    hts_log_print(w->opt, LOG_ERROR | LOG_ERRNO,
                  "WARC: could not finish writing %s",
                  warc_seg_path(w, w->seg, HTS_BUF(buf)));
    w->failed = HTS_TRUE;
    w->reported = HTS_TRUE;
  }
  w->f = NULL;
}

void warc_close(warc_writer *w) {
  size_t i;
  if (w == NULL)
    return;
  warc_close_file(w);
  if (warc_commit(w)) {
    warc_cdx_flush(w); /* sort + write <base>.cdx beside the archive */
#if HTS_USEOPENSSL
    if (w->wacz_on) /* package once the segment(s) + .cdx are closed on disk */
      warc_wacz_package(w);
#endif
  }
  if (w->seen != NULL)
    coucal_delete(&w->seen);
  for (i = 0; i < TypedArraySize(w->cdx_lines); i++)
    freet(TypedArrayNth(w->cdx_lines, i));
  TypedArrayFree(w->cdx_lines);
  freet(w->cdx_path);
  for (i = 0; i < TypedArraySize(w->page_lines); i++)
    freet(TypedArrayNth(w->page_lines, i));
  TypedArrayFree(w->page_lines);
  freet(w->base_path);
  freet(w->arc_path);
  freet(w->main_url);
  freet(w->main_date);
  freet(w->cur_seg);
  freet(w->seg_base);
  freet(w->info_fields);
  freet(w);
}

hts_boolean warc_surt(const char *url, hts_buf out) {
  wbuf b;
  hts_boolean rc = HTS_FALSE;
  memset(&b, 0, sizeof(b));
  if (surt_canon(url, &b) == 0 && wbuf_add(&b, "", 1) == 0 &&
      TypedArraySize(b) <= out.size) {
    hts_buf_cpy(out, TypedArrayElts(b));
    rc = HTS_TRUE;
  }
  wbuf_free(&b);
  return rc;
}

void warc_close_opt(httrackp *opt) {
  hts_boolean lost = opt->state.warc == WARC_LOST;

  if (warc_live(opt->state.warc)) {
    warc_writer *const w = (warc_writer *) opt->state.warc;

    warc_close_file(w); /* a loss there must count before w is freed */
    lost = w->reported;
    warc_close(w);
  }
  /* final: teardown still finalizes slots, and a reopen there would orphan a
     .tmp nobody closes (#1060) */
  opt->state.warc = lost ? WARC_LOST : WARC_DISABLED;
}

hts_boolean warc_lost_opt(const httrackp *opt) {
  return opt->state.warc == WARC_LOST;
}

hts_boolean warc_abort_opt(httrackp *opt) {
  hts_boolean lost = opt->state.warc == WARC_LOST;

  if (warc_live(opt->state.warc)) {
    warc_writer *const w = (warc_writer *) opt->state.warc;

    warc_close_file(w); /* a loss there must count before w is freed */
    lost = w->reported;
    /* the session is rolling back, so this run must replace nothing */
    w->failed = HTS_TRUE;
    warc_close(w);
  }
  opt->state.warc = WARC_DISABLED;
  return lost;
}

/* ---- one transaction ---- */

int warc_write_transaction(warc_writer *w, const char *target_uri,
                           const char *ip, const char *req_hdr,
                           const char *resp_hdr, warc_body body,
                           const char *content_type, int statuscode,
                           int unchanged_kind, int truncated) {
  wbuf http;
  char resp_id[64];
  char pdig[33];
  int have_pdig;
  int is_revisit = 0;
  const char *profile = NULL;
  const char *refers_uri = NULL;
  const char *refers_date = NULL;
  char refers_buf[HTS_URLMAXSIZE * 2 + 64];
  int has_payload;
  int emit_body;
  int rc = -1;
  char statusbuf[16];
  char mimebuf[256];

  if (resp_hdr == NULL) {
    w->failed = HTS_TRUE;
    return -1;
  }

  /* CDXJ status/mime (from the caller's status and the response Content-Type).
   */
  snprintf(statusbuf, sizeof(statusbuf), "%d", statuscode);
  warc_http_header_value(resp_hdr, "Content-Type", HTS_BUF(mimebuf));
  /* a 304 declares no type, so index the one only the caller knows */
  if (mimebuf[0] == '\0' && content_type != NULL)
    strclipbuff(mimebuf, sizeof(mimebuf), content_type);

  /* A payload exists (for digesting) unless this is a bodyless 304. */
  has_payload = (body.len > 0 && warc_body_has_source(body) &&
                 unchanged_kind != WARC_UNCHANGED_SERVER_304);

  /* Payload digest drives identical-payload-digest dedup (OpenSSL only). */
  have_pdig = has_payload ? payload_digest_b32(body, pdig) : 0;

  if (unchanged_kind == WARC_UNCHANGED_SERVER_304) {
    is_revisit = 1;
    profile = "http://netpreserve.org/warc/1.1/revisit/server-not-modified";
    /* Replay resolves a revisit by this field alone, and a 304 stands in for
       the same URL. WARC-Refers-To-Date is absent because the cache keeps the
       document's Last-Modified, not the previous capture time. */
    refers_uri = target_uri;
    /* Served from cache: the payload sits in the previous archive, not here. */
    w->unbacked_revisits++;
  } else if (unchanged_kind == WARC_UNCHANGED_ENGINE_FORCED) {
    /* An empty body looks digest-less to has_payload, but sha1 of nothing is
       a valid digest, so compute it here. */
    if (!have_pdig && body.len == 0 && warc_body_has_source(body))
      have_pdig = payload_digest_b32(body, pdig);
    /* Served from cache with no exchange either way: still unbacked. */
    w->unbacked_revisits++;
    /* Without OpenSSL there is no digest for a revisit to point at and no
       exchange to record as a response, so write nothing (#839). */
    if (!have_pdig)
      return 0;
    is_revisit = 1;
    profile =
        "http://netpreserve.org/warc/1.1/revisit/identical-payload-digest";
    refers_uri = target_uri;
  } else if (have_pdig && w->seen != NULL) {
    void *prev = NULL;
    if (coucal_read_pvoid(w->seen, pdig, &prev) && prev != NULL) {
      char *slot = (char *) prev;
      char *sep = strchr(slot, '\001');
      is_revisit = 1;
      profile =
          "http://netpreserve.org/warc/1.1/revisit/identical-payload-digest";
      if (sep != NULL &&
          hts_buf_put_span(HTS_BUF(refers_buf), hts_span_between(slot, sep))) {
        refers_uri = refers_buf;
        refers_date = sep + 1;
      }
    }
  }

  /* Both revisit kinds (server-304 and identical-payload-digest) are bodyless;
     only a full response carries the payload (F1). */
  emit_body = has_payload && !is_revisit;

  /* Full response rewrites Content-Length and keeps Content-Encoding verbatim
     (see normalize_http_headers); a revisit keeps the original headers. */
  memset(&http, 0, sizeof(http));
  if (normalize_http_headers(resp_hdr, emit_body ? (long long) body.len : -1,
                             &http) != 0) {
    wbuf_free(&http);
    w->failed = HTS_TRUE; /* a lost record must not replace a whole run */
    return -1;
  }

  /* Response first, because its id links the request via WARC-Concurrent-To.
     Tag WARC-Truncated only on a full response, since a revisit is a dedup. */
  resp_id[0] = '\0';
  {
    const warc_record resp = {
        .type = is_revisit ? "revisit" : "response",
        .content_type = "application/http;msgtype=response",
        .target_uri = target_uri,
        .ip = ip,
        .refers_uri = refers_uri,
        .refers_date = refers_date,
        .profile = profile,
        .payload_digest = have_pdig ? pdig : NULL,
        .truncated = emit_body ? warc_truncated_reason(truncated) : NULL,
        .cdx_status = statusbuf,
        .cdx_mime = mimebuf,
        .http_section = HTS_TRUE,
        .http_hdr = wbuf_span(&http),
        .has_body = emit_body,
        .body = body,
    };
    const int resp_rc = warc_emit(w, &resp, resp_id);

    wbuf_free(&http);
    if (resp_rc != 0)
      return -1;
  }

  if (req_hdr != NULL && req_hdr[0] != '\0') {
    const warc_record req = {
        .type = "request",
        .content_type = "application/http;msgtype=request",
        .target_uri = target_uri,
        .concurrent_to = resp_id,
        .has_body = HTS_TRUE,
        .body = warc_body_mem(hts_span_of(req_hdr)),
    };

    if (warc_emit(w, &req, NULL) != 0)
      return -1;
  }

  /* Record this payload for later identical-payload-digest revisits. */
  if (!is_revisit && have_pdig && w->seen != NULL && target_uri != NULL) {
    char date[32];
    char *slot;
    size_t need;
    hts_now_iso8601(date);
    need = strlen(target_uri) + 1 + strlen(date) + 1;
    slot = malloct(need);
    if (slot != NULL) {
      snprintf(slot, need, "%s\001%s", target_uri, date);
      if (coucal_write_pvoid(w->seen, pdig, slot) == 0) {
        /* replaced an existing entry: coucal freed the old value */
      }
    }
  }

  (void) statuscode;
  rc = 0;
  return rc;
}

/* ---- one non-HTTP capture ---- */

int warc_write_resource(warc_writer *w, const char *target_uri, const char *ip,
                        const char *content_type, warc_body body,
                        int truncated) {
  char pdig[33];
  int has_body = (body.len > 0 && warc_body_has_source(body));
  int have_pdig = has_body ? payload_digest_b32(body, pdig) : 0;
  /* resource: the block is the raw payload, its own MIME is the record's
     Content-Type, and there is no HTTP request/response envelope. */
  const warc_record rec = {
      .type = "resource",
      .content_type = (content_type != NULL && content_type[0] != '\0')
                          ? content_type
                          : "application/octet-stream",
      .target_uri = target_uri,
      .ip = ip,
      .payload_digest = have_pdig ? pdig : NULL,
      .truncated = warc_truncated_reason(truncated),
      .cdx_mime = content_type,
      .has_body = has_body,
      .body = body,
  };

  return warc_emit(w, &rec, NULL);
}

/* ---- engine emit hook ---- */

static void warc_log_lost(httrackp *opt, warc_writer *w, const char *uri) {
  if (w->reported)
    return;
  w->reported = HTS_TRUE;
  hts_log_print(opt, LOG_ERROR | LOG_ERRNO,
                "WARC: could not write %s, so this run's archive stops there",
                uri);
}

void warc_write_backtransaction(httrackp *opt, lien_back *back) {
  warc_writer *w;
  char uri[HTS_URLMAXSIZE * 4 + 16];
  char ip[128];
  warc_body body;
  const char *resp_hdr;
  char synth[512];
  int unchanged_kind;
  int is_ftp;

  if (opt->state.warc == WARC_DISABLED || opt->state.warc == WARC_LOST)
    return;
  if (opt->state.warc == NULL) {
    w = warc_open(opt, StringBuff(opt->warc_file));
    if (w == NULL) {
      opt->state.warc = WARC_LOST; /* asked for and not produced */
      hts_log_print(opt, LOG_ERROR, "could not create WARC archive %s",
                    StringBuff(opt->warc_file));
      return;
    }
    opt->state.warc = w;
  }
  w = (warc_writer *) opt->state.warc;
  /* records after a lost one would sit past a cut or missing record */
  if (w->failed || !statuscode_is_http(back->r.statuscode))
    return;

  is_ftp = hts_starts_with_ci(back->url_adr, "ftp://");
  snprintf(uri, sizeof(uri), "%s%s%s",
           link_has_authority(back->url_adr) ? "" : "http://", back->url_adr,
           back->url_fil);

  ip[0] = '\0';
  SOCaddr_inetntoa(ip, sizeof(ip), back->r.address);

  if (!back->r.is_write) {
    body = warc_body_mem(hts_blk_body(&back->r));
  } else {
    LLint fs;
    body.p = NULL;
    body.path = back->url_sav;
    fs = fsize_utf8(body.path);
    /* F4: an on-disk body past size_t (LLP32/ILP32, >4GB) would wrap the length
       used as Content-Length; drop the body rather than desync the record. */
    if (fs > 0 && (uint64_t) fs <= (uint64_t) (size_t) -1)
      body.len = (size_t) fs;
    else
      body.len = 0;
  }

  /* FTP has no HTTP envelope: one resource record carrying the payload. */
  if (is_ftp) {
    if (warc_write_resource(w, uri, ip, back->r.contenttype, body,
                            back->r.warc_truncated) != 0)
      warc_log_lost(opt, w, uri);
    return;
  }

  /* Prefer the spooled coded body so the record stores it verbatim; the digest
     is then over the coded payload. */
  if (back->r.warc_rawpath != NULL && back->r.warc_rawsize > 0 &&
      (uint64_t) back->r.warc_rawsize <= (uint64_t) (size_t) -1) {
    body.p = NULL;
    body.path = back->r.warc_rawpath;
    body.len = (size_t) back->r.warc_rawsize;
  }

  if (!back->r.notmodified || !opt->is_update)
    unchanged_kind = WARC_UNCHANGED_NONE;
  else if (back->r.warc_forced_notmodified)
    unchanged_kind = WARC_UNCHANGED_ENGINE_FORCED;
  else
    unchanged_kind = WARC_UNCHANGED_SERVER_304;

  /* Prefer the stashed raw headers; synthesize a minimal status line for the
     header-less (HTTP/0.9-style) responses that never carried a header block.
   */
  resp_hdr = back->r.warc_resphdr;
  if (resp_hdr == NULL) {
    snprintf(synth, sizeof(synth), "HTTP/1.1 %d %s\r\nContent-Type: %s\r\n\r\n",
             back->r.statuscode, back->r.msg[0] ? back->r.msg : "OK",
             back->r.contenttype[0] ? back->r.contenttype
                                    : "application/octet-stream");
    resp_hdr = synth;
  }

  if (warc_write_transaction(w, uri, ip, back->r.warc_reqhdr, resp_hdr, body,
                             back->r.contenttype, back->r.statuscode,
                             unchanged_kind, back->r.warc_truncated) != 0)
    warc_log_lost(opt, w, uri);
}
