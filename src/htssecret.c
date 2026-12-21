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
/* File: htssecret.c subroutines:                              */
/*       Secret redaction for logs and headers                  */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htscore.h"
#include "htsbase.h"
#include "htslib.h"
#include "htsthread.h"

/* The backstop: the passwords and tokens the engine has seen, hidden by value
   in every log line, behind the per-site masking. */
typedef struct hts_secret_set {
  htsmutex lock;
  int count;
  hts_boolean full;    /* a secret was refused for want of room */
  hts_boolean toolong; /* a secret was refused for its length */
  char *item[HTS_SECRET_MAX];
  size_t len[HTS_SECRET_MAX];
  hts_secret_kind kind[HTS_SECRET_MAX];
} hts_secret_set;

void hts_secret_init(httrackp *opt) {
  hts_secret_set *const set = calloct(1, sizeof(hts_secret_set));

  if (set != NULL)
    hts_mutexinit(&set->lock);
  opt->secrets = set;
}

void hts_secret_free(httrackp *opt) {
  hts_secret_set *set = (hts_secret_set *) opt->secrets;
  int i;

  if (set == NULL)
    return;
  for (i = 0; i < set->count; i++)
    freet(set->item[i]);
  hts_mutexfree(&set->lock);
  freet(set);
  opt->secrets = NULL;
}

void hts_secret_add(httrackp *opt, hts_span s, hts_secret_kind kind) {
  hts_secret_set *const set =
      opt != NULL ? (hts_secret_set *) opt->secrets : NULL;
  hts_boolean warn = HTS_FALSE, warnlong = HTS_FALSE;
  int i;

  if (set == NULL || s.len == 0 ||
      (kind == HTS_SECRET_HEADER && s.len < HTS_SECRET_TOKEN))
    return;
  hts_mutexlock(&set->lock);
  for (i = 0; i < set->count; i++)
    if (set->kind[i] == kind && set->len[i] == s.len &&
        memcmp(set->item[i], s.p, s.len) == 0)
      break;
  if (s.len > HTS_SECRET_MAXLEN) {
    warnlong = set->toolong ? HTS_FALSE : HTS_TRUE;
    set->toolong = HTS_TRUE;
  } else if (i == set->count) {
    if (set->count < HTS_SECRET_MAX) {
      char *const copy = hts_span_dup(s);

      if (copy != NULL) {
        set->item[set->count] = copy;
        set->len[set->count] = s.len;
        set->kind[set->count] = kind;
        set->count++;
      }
    } else if (!set->full) {
      set->full = HTS_TRUE;
      warn = HTS_TRUE;
    }
  }
  hts_mutexrelease(&set->lock);
  // the log line takes the lock again
  if (warn)
    hts_log_print(opt, LOG_WARNING,
                  "more than %d passwords seen: the log hides the later ones"
                  " only where they stand in a URL",
                  HTS_SECRET_MAX);
  if (warnlong)
    hts_log_print(opt, LOG_WARNING,
                  "a password or token is over %d bytes, so the log hides it"
                  " only in a URL login or a known header",
                  HTS_SECRET_MAXLEN);
}

/* Learns the password of the login that starts at START, if any. */
static void secret_add_login_at(httrackp *opt, const char *start) {
  const char *host, *colon;
  char pass[HTS_SECRET_MAXLEN];

  // up to the first '/', so a password with a raw '?', '#' or '\' is learnt
  host = strrchr_limit(start, '@', strchr(start, '/'));
  if (host == NULL)
    return;
  colon = memchr(start, ':', (size_t) (host - 1 - start));
  if (colon == NULL)
    return;
  hts_secret_add(opt, hts_span_between(colon + 1, host - 1), HTS_SECRET_LOGIN);
  // the Basic login is sent unescaped
  if (memchr(colon + 1, '%', (size_t) (host - 1 - (colon + 1))) != NULL &&
      hts_buf_put_span(HTS_BUF(pass), hts_span_between(colon + 1, host - 1))) {
    char plain[HTS_SECRET_MAXLEN + 1];
    const char *const p = unescape_http(plain, sizeof(plain), pass);

    hts_secret_add(opt, hts_span_of(p), HTS_SECRET_LOGIN);
  }
}

void hts_secret_add_login(httrackp *opt, const char *url) {
  const char *start, *stored;

  if (url == NULL)
    return;
  start = login_start(url);
  stored = adr_jump_protocol(url);
  secret_add_login_at(opt, start);
  // a stored "https:u:p@h" logs in as user "https" with password "u:p"
  if (stored != start)
    secret_add_login_at(opt, stored);
}

/* Does a word start at s + i, after the line start, a blank, a quote, '(' or
   '<', or right after "://"? */
static hts_boolean word_start(const char *s, size_t i) {
  return i == 0 || strchr(HTS_BLANKS "\"'(<", s[i - 1]) != NULL ||
                 (i >= 3 && strncmp(s + i - 3, "://", 3) == 0)
             ? HTS_TRUE
             : HTS_FALSE;
}

/* Does c end the word a login's userinfo starts in? */
static hts_boolean login_stop(char c) {
  return strchr("/ \t\r\n", c) != NULL ? HTS_TRUE : HTS_FALSE;
}

/* Does the n bytes at s.p + i stand as a login, as in "SECRET@" or
   "user:SECRET@", whose userinfo starts a word? word is the offset just past
   the last login_stop() byte before i, or 0. *steps counts the bytes read. */
static hts_boolean login_at(hts_span s, size_t i, size_t n, size_t word,
                            size_t *steps) {
  // schemes whose "name:local@host" is an address, not a login
  static const char *const opaque[] = {"mailto", "news", "sip",
                                       "sips",   "tel",  "xmpp"};
  size_t u = i, k;

  (*steps)++;
  if (i != 0 && s.p[i - 1] == ':') {
    u = word;
    for (k = 0; k < sizeof(opaque) / sizeof(opaque[0]); k++) {
      const hts_span scheme = hts_span_of(opaque[k]);

      if (scheme.len == i - 1 - u) {
        *steps += scheme.len;
        if (hts_span_eq_ci(hts_span_at(s.p + u, scheme.len), scheme))
          return HTS_FALSE;
      }
    }
  }
  return word_start(s.p, u);
}

/* Returns the length of the longest secret of set standing at s.p + i, or 0. A
   URL password counts only as a login, a header token anywhere. word is as for
   login_at(), and *steps counts the secrets tried and the bytes compared. */
static size_t secret_at(const hts_secret_set *set, hts_span s, size_t i,
                        size_t word, size_t *steps) {
  size_t best = 0;
  int k;

  for (k = 0; k < set->count; k++) {
    const size_t n = set->len[k];
    const hts_boolean login = set->kind[k] != HTS_SECRET_HEADER;

    (*steps)++;
    if (n <= best || n > s.len - i ||
        (login && (n == s.len - i || s.p[i + n] != '@')))
      continue;
    *steps += n;
    if (memcmp(s.p + i, set->item[k], n) != 0)
      continue;
    if (!login || login_at(s, i, n, word, steps))
      best = n;
  }
  return best;
}

/* Copies s to out, if not NULL, with each secret of set replaced. Returns the
   length written, and adds the work done to *steps. Each byte is read once to
   track where its word starts, so a line costs linear time per secret. */
static size_t secret_scan(const hts_secret_set *set, hts_span s, char *out,
                          size_t *steps) {
  size_t i = 0, o = 0, word = 0;

  while (i < s.len) {
    const size_t n = secret_at(set, s, i, word, steps);
    const size_t next = i + (n != 0 ? n : 1);

    if (n != 0) {
      if (out != NULL)
        memcpy(out + o, "***", 3);
      o += 3;
    } else {
      if (out != NULL)
        out[o] = s.p[i];
      o++;
    }
    for (; i < next; i++) {
      (*steps)++;
      if (login_stop(s.p[i]))
        word = i + 1;
    }
  }
  return o;
}

/* Returns a copy of s with each secret of opt as ***, allocated with malloct,
   its length in *outlen. NULL when no secret is known, or *outlen set to 0 too
   when out of memory. */
static char *secret_mask(httrackp *opt, hts_span s, size_t *outlen) {
  hts_secret_set *const set =
      opt != NULL ? (hts_secret_set *) opt->secrets : NULL;
  char *out = NULL;

  *outlen = 1;
  if (set == NULL)
    return NULL;
  hts_mutexlock(&set->lock);
  if (set->count != 0) {
    size_t steps = 0;

    *outlen = secret_scan(set, s, NULL, &steps);
    out = malloct(*outlen + 1);
    if (out != NULL) {
      secret_scan(set, s, out, &steps);
      out[*outlen] = '\0';
    } else
      *outlen = 0;
  }
  hts_mutexrelease(&set->lock);
  return out;
}

size_t secret_mask_steps(httrackp *opt, hts_span s) {
  hts_secret_set *const set =
      opt != NULL ? (hts_secret_set *) opt->secrets : NULL;
  size_t steps = 0;

  if (set == NULL)
    return 0;
  hts_mutexlock(&set->lock);
  (void) secret_scan(set, s, NULL, &steps);
  hts_mutexrelease(&set->lock);
  return steps;
}

/* Writes s to fp, with each secret of opt as ***. */
static void hts_secret_fwrite(httrackp *opt, FILE *fp, hts_span s) {
  size_t n;
  char *masked = secret_mask(opt, s, &n);

  if (masked != NULL)
    fwrite(masked, 1, n, fp);
  else if (n == 0)
    fputs("<out of memory>", fp);
  else
    fwrite(s.p, 1, s.len, fp);
  freet(masked);
}

/* Does opt know a secret? */
static hts_boolean secrets_known(httrackp *opt) {
  hts_secret_set *const set =
      opt != NULL ? (hts_secret_set *) opt->secrets : NULL;
  hts_boolean known;

  if (set == NULL)
    return HTS_FALSE;
  hts_mutexlock(&set->lock);
  known = set->count != 0 ? HTS_TRUE : HTS_FALSE;
  hts_mutexrelease(&set->lock);
  return known;
}

char *secret_masked_copy(httrackp *opt, hts_span s) {
  size_t n;
  char *masked = secret_mask(opt, s, &n);
  char *copy;

  if (masked != NULL || n == 0)
    return masked;
  copy = malloct(s.len + 1);
  if (copy != NULL) {
    memcpy(copy, s.p, s.len);
    copy[s.len] = '\0';
  }
  return copy;
}

/* vfprintf() to fp, with each secret of opt as ***. */
void secret_vfprintf(httrackp *opt, FILE *fp,
                     HTS_FORMAT_STRING const char *format, va_list args) {
  va_list args_copy;
  int n;
  char *line;

  if (!secrets_known(opt)) {
    (void) vfprintf(fp, format, args);
    return;
  }
  va_copy(args_copy, args);
  n = vsnprintf(NULL, 0, format, args_copy);
  va_end(args_copy);
  if (n < 0)
    return;
  line = malloct((size_t) n + 1);
  if (line == NULL) {
    fputs("<out of memory>", fp);
    return;
  }
  (void) vsnprintf(line, (size_t) n + 1, format, args);
  hts_secret_fwrite(opt, fp, hts_span_at(line, (size_t) n));
  freet(line);
}

void hts_secret_fprintf(httrackp *opt, FILE *fp,
                        HTS_FORMAT_STRING const char *format, ...) {
  va_list args;

  va_start(args, format);
  secret_vfprintf(opt, fp, format, args);
  va_end(args);
}

HTSEXT_API void hts_hide_secrets(httrackp *opt, char *s, size_t size) {
  size_t n;
  char *masked;

  if (size == 0)
    return;
  masked = secret_mask(opt, hts_span_of(s), &n);
  if (masked != NULL) {
    strclipbuff(s, size, masked);
  } else if (n == 0)
    s[0] = '\0';
  freet(masked);
}

void fprint_redacted(FILE *fp, size_t len) {
  fprintf(fp, "<redacted, %lu bytes>", (unsigned long) len);
}

/* Only the -%H log hides these fields, because they carry logins. */
static const char *const secret_fields[] = {HTS_SPAN_WORDS(
    "Authorization", "Proxy-Authorization", "Cookie", "Set-Cookie")};

/* The -%H log hides the login of the URL these fields carry. */
static const char *const url_fields[] = {
    HTS_SPAN_WORDS("Location", "Content-Location", "Referer")};

/* Writes the line buff with the login of its URL, from keep up to end,
   masked. Returns HTS_FALSE, writing nothing, when out of memory. */
static hts_boolean fprint_url_span(httrackp *opt, FILE *fp, hts_span buff,
                                   size_t keep, size_t end) {
  char *line = malloct(2 * end + 8);

  if (line == NULL)
    return HTS_FALSE;
  memcpy(line, buff.p, end);
  line[end] = '\0';
  {
    const char *const url =
        url_nologin_r(hts_buf_at(line + end + 1, end + 7), line + keep);

    hts_secret_fwrite(opt, fp, hts_span_at(line, keep));
    hts_secret_fwrite(opt, fp, hts_span_of(url));
    hts_secret_fwrite(opt, fp, hts_span_skip(buff, end));
  }
  freet(line);
  return HTS_TRUE;
}

/* Writes the header line buff with the login of its URL value masked. Returns
   HTS_FALSE, writing nothing, when out of memory. */
static hts_boolean fprint_url_field(httrackp *opt, FILE *fp, hts_span buff) {
  const hts_span url = hts_span_trim(
      hts_span_skip(buff, hts_span_find(buff, ':') + 1), HTS_TABORSPACES, "");

  return fprint_url_span(opt, fp, buff, (size_t) (url.p - buff.p), buff.len);
}

/* Writes the request line buff with the login of its target masked, as a
   proxied ftp:// target carries one. Returns HTS_FALSE, writing nothing, when
   buff is no "METHOD target HTTP/" line or out of memory. */
static hts_boolean fprint_request_line(httrackp *opt, FILE *fp, hts_span buff) {
  const size_t target = hts_span_find(buff, ' ') + 1;
  size_t version;

  if (target > buff.len)
    return HTS_FALSE;
  version = target + hts_span_find(hts_span_skip(buff, target), ' ');
  if (!hts_span_starts_with(hts_span_skip(buff, version),
                            hts_span_of(" HTTP/")))
    return HTS_FALSE;
  return fprint_url_span(opt, fp, buff, target, version);
}

/* Finds the secret of the userinfo at the authority a: the password after the
   first ':', or a user alone, up to the last '@' before the first '/'. That
   reaches past the '?', '#' or '\' where jump_identification_const() stops,
   so a password a user typed with one is masked too. A token also ends at a
   blank. Returns HTS_FALSE when there is no userinfo. */
static hts_boolean userinfo_password(const char *a, hts_boolean token,
                                     const char **pass, const char **at) {
  const char *end = a + strcspn(a, token ? "/ \t\r\n" : "/");
  const char *colon;

  while (end > a && end[-1] != '@')
    end--;
  if (end == a)
    return HTS_FALSE;
  colon = memchr(a, ':', (size_t) (end - 1 - a));
  *pass = colon != NULL ? colon + 1 : a;
  *at = end - 1;
  return HTS_TRUE;
}

/* The masked copy: dst (NULL to only count) holds o bytes, and the source is
   copied up to p. */
typedef struct {
  char *dst;
  size_t o;
  const char *p;
} mask_out;

static void mask_copy(mask_out *m, hts_span src) {
  if (m->dst != NULL)
    memcpy(m->dst + m->o, src.p, src.len);
  m->o += src.len;
}

/* Masks the login secret of the address at a, if any, and moves *i past it. */
static void mask_at(mask_out *m, const char *a, hts_boolean token,
                    const char **i) {
  const char *pass, *at;

  if (!userinfo_password(adr_jump_protocol(a), token, &pass, &at))
    return;
  mask_copy(m, hts_span_between(m->p, pass));
  mask_copy(m, hts_span_of("***"));
  m->p = *i = at;
}

/* Copies s to dst, or only counts when dst is NULL, with the login secret of
   each address written as ***. Returns the length. */
static size_t mask_passwords(const char *s, char *dst, hts_mask_mode mode) {
  mask_out m = {dst, 0, s};
  const char *i = s;

  if (mode == HTS_MASK_ADDR)
    mask_at(&m, s, HTS_FALSE, &i);
  else
    for (; *i != '\0'; i++)
      // a token that is no filter is a start URL
      if ((i == s || strchr(HTS_BLANKS, i[-1]) != NULL) &&
          strchr(HTS_BLANKS "+-", *i) == NULL)
        mask_at(&m, i, HTS_TRUE, &i);
  mask_copy(&m, hts_span_at(m.p, strlen(m.p) + 1));
  return m.o - 1;
}

char *hts_mask_passwords(const char *s, hts_mask_mode mode) {
  const size_t len = mask_passwords(s, NULL, mode);
  char *const dst = (char *) malloct(len + 1);

  if (dst != NULL)
    mask_passwords(s, dst, mode);
  return dst;
}

/* Does LINE, without its CR or LF, carry a secret field? A name with no colon
   behind it counts, its value then starting after the next blank. A fold or a
   leading ':' takes that path too and never matches. */
static hts_boolean secret_field(hts_span line, hts_span *name,
                                hts_span *value) {
  hts_header_split(line, name, value);
  if (hts_span_empty(*name)) {
    *name = hts_span_at(line.p, hts_span_find_any(line, HTS_TABORSPACES));
    *value = hts_span_trim(hts_span_skip(line, name->len), HTS_TABORSPACES,
                           HTS_TABORSPACES);
  }
  return hts_span_index_ci(*name, secret_fields) >= 0;
}

void hts_secret_add_headers(httrackp *opt, const char *headers) {
  const char *p = headers;

  while (p != NULL && *p != '\0') {
    const hts_span line = hts_span_at(p, strcspn(p, "\r\n"));
    hts_span name, value;

    // a cookie value is often a plain word, and -%H hides the whole header
    if (secret_field(line, &name, &value) &&
        !hts_span_eq_ci(name, hts_span_of("Cookie")) &&
        !hts_span_eq_ci(name, hts_span_of("Set-Cookie"))) {
      // the whole value, then the credentials after the scheme ("Basic TOKEN")
      const hts_span cred = hts_span_trim(
          hts_span_skip(value, hts_span_find_any(value, HTS_TABORSPACES)),
          HTS_TABORSPACES, "");

      hts_secret_add(opt, value, HTS_SECRET_HEADER);
      hts_secret_add(opt, cred, HTS_SECRET_HEADER);
    }
    p = line.p + line.len;
    p += strspn(p, "\r\n");
  }
}

void fprintfio(FILE *fp, const char *buff, const char *prefix, httrackp *opt) {
  const char *const start = buff;
  hts_boolean nl = HTS_TRUE;
  hts_boolean secret = HTS_FALSE;

  while (*buff != '\0') {
    const size_t len = strcspn(buff, "\r\n");

    if (len != 0) {
      const hts_span line = hts_span_at(buff, len);
      hts_span name, value;
      const hts_boolean field = secret_field(line, &name, &value);
      size_t keep;

      /* a folded line continues the value above it */
      if (*buff != ' ' && *buff != '\t')
        secret = field;
      keep = secret ? (size_t) (value.p - buff) : len;
      if (nl)
        fprintf(fp, "%s", prefix);
      nl = HTS_FALSE;
      if (!(buff == start && fprint_request_line(opt, fp, line)) &&
          (secret || *buff == ' ' || *buff == '\t' ||
           !header_name_in(buff, url_fields) ||
           !fprint_url_field(opt, fp, line))) {
        hts_secret_fwrite(opt, fp, hts_span_at(buff, keep));
        if (keep < len)
          fprint_redacted(fp, len - keep);
      }
    }
    buff += len;
    if (*buff == '\n') {
      fprintf(fp, "\r\n");
      nl = HTS_TRUE;
    }
    if (*buff != '\0')
      buff++;
  }
}

/* See htslib.h. */
const char *hts_header_shown(httrackp *opt, const char *line, hts_buf dst) {
  const size_t len = strcspn(line, "\r\n");
  const char *const colon = memchr(line, ':', len);
  hts_span name, field;
  const hts_boolean secret =
      secret_field(hts_span_at(line, len), &name, &field);
  size_t keep = secret          ? (size_t) (field.p - line)
                : colon != NULL ? (size_t) (colon - line) + 1
                                : len;
  char value[HTS_URLMAXSIZE * 2];

  while (keep < len && (line[keep] == ' ' || line[keep] == '\t'))
    keep++;
  // once the name is clipped, no room is left for the value
  if (hts_buf_put_span_clip(dst, hts_span_at(line, keep)) && keep < len) {
    const hts_buf tail = hts_buf_skip(dst, keep);

    if (secret) {
      // a clipped marker still hides the value
      if (!hts_buf_printf(tail, "<redacted, %lu bytes>",
                          (unsigned long) (len - keep)))
        (void) hts_buf_cpy_clip(tail, "<redacted>");
    } else {
      /* a header line from argv is shorter than value */
      (void) !hts_buf_put_span_clip(HTS_BUF(value),
                                    hts_span_at(line + keep, len - keep));
      if (header_name_in(line, url_fields)) {
        char masked[HTS_URLMAXSIZE * 2];

        (void) hts_buf_cpy_clip(tail, url_nologin_r(HTS_BUF(masked), value));
      } else {
        (void) hts_buf_cpy_clip(tail, value);
      }
    }
  }
  hts_hide_secrets(opt, dst.p, dst.size);
  return dst.p;
}
