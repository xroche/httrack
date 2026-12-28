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
/* File: htswinprofile.c subroutines:                           */
/*       winprofile.ini settings to engine options               */
/* ------------------------------------------------------------ */

/* The order and the flags follow WinHTTrack's compute_options() and lance()
   (httrack-windows, WinHTTrack/Shell.cpp). A checkbox takes its flags from
   data/winprofile-keys.tsv. */

#include "htswinprofile.h"

#include "htsalias.h"
#include "htsarrays.h"
#include "htsbuf.h"
#include "htsbundle.h"
#include "htscoremain.h"
#include "htsctype.h"
#include "htsencoding.h"
#include "htslib.h"
#include "htssafe.h"
#include "htsstrings.h"
#include "htsurlport.h"
#include "winprofile-keys.h"

#include <float.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>

/* WinHTTrack reads a line into 32000 bytes and keeps 31999 of them. */
#define WP_LINE_MAX 31999

/* The user-defined -N row of the Build list, past the 14 fixed structures. */
#define WP_BUILD_USERDEF 14

typedef TypedArray(char *) wp_words;

/* argv[0] for hts_check_argv(), which never writes it. */
static char wp_prog[] = "httrack";

typedef struct {
  char *raw[WINPROFILE_KEY_COUNT]; /* first value of each key, still escaped */
  char *charset;
  hts_boolean *used;
  wp_words words;
  wp_words dropped; /* refused scan words and alias rules, when wanted */
  hts_boolean want_dropped;
  hts_boolean failed;
} wp_ctx;

static int wp_find(hts_span key) {
  int i;

  for (i = 0; i < WINPROFILE_KEY_COUNT; i++)
    if (hts_span_eq(key, hts_span_of(winprofile_keys[i].key)))
      return i;
  return -1;
}

static char *wp_dup(wp_ctx *c, hts_span s) {
  char *const d = c->failed ? NULL : (char *) malloct(s.len + 1);

  if (d == NULL) {
    c->failed = HTS_TRUE;
    return NULL;
  }
  memcpy(d, s.p, s.len);
  d[s.len] = '\0';
  return d;
}

/* Keep the first "key=value" of each key, as WinHTTrack's reader does. */
static void wp_store(wp_ctx *c, hts_span line) {
  hts_span key, value;
  int row;

  if (!hts_span_split(line, '=', &key, &value))
    return;
  /* WinHTTrack matches this one key in any case. */
  if (hts_span_eq_ci(key, hts_span_of("Charset"))) {
    if (c->charset == NULL)
      c->charset = wp_dup(c, value);
    return;
  }
  /* The analyzer loses a value stored at a wp_find() row, so search here. */
  for (row = 0; row < WINPROFILE_KEY_COUNT; row++) {
    if (hts_span_eq(key, hts_span_of(winprofile_keys[row].key))) {
      if (c->raw[row] == NULL)
        c->raw[row] = wp_dup(c, value);
      return;
    }
  }
}

/* Split the text as linput() would: CR, TAB and FF dropped and a NUL ending the
   line. A line past WP_LINE_MAX fails the call rather than losing its tail. An
   empty line ends the file. */
static void wp_read_lines(wp_ctx *c, hts_span rest) {
  String line = STRING_EMPTY;

  while (rest.len != 0) {
    const hts_span raw = hts_span_take_until(&rest, "\n");
    size_t i;

    rest = hts_span_skip(rest, 1);
    StringClear(line);
    for (i = 0; i < raw.len && raw.p[i] != '\0'; i++) {
      const char ch = raw.p[i];

      if (ch == '\r' || ch == '\t' || ch == '\f')
        continue;
      if (StringLength(line) == WP_LINE_MAX) {
        c->failed = HTS_TRUE;
        break;
      }
      StringAddchar(line, ch);
    }
    if (StringLength(line) == 0)
      break;
    wp_store(c, hts_span_at(StringBuff(line), StringLength(line)));
  }
  StringFree(line);
}

/* An older spelling of a key stands in for it when the file lacks the key.
   The ISO 9660 keys, one bit of Dos rather than a new name, are read in
   wp_compact(). */
static void wp_legacy(wp_ctx *c) {
  int i;

  for (i = 0; i < WINPROFILE_KEY_COUNT; i++) {
    const char *const to = winprofile_keys[i].legacy_of;
    int row;

    if (to[0] == '\0' || strcmp(to, "Dos") == 0)
      continue;
    row = wp_find(hts_span_of(to));
    if (row < 0)
      c->failed = HTS_TRUE;
    else if (c->raw[i] != NULL && c->raw[row] == NULL)
      c->raw[row] = wp_dup(c, hts_span_of(c->raw[i]));
  }
}

/* sscanf("%d") without its overflow: DFLT when S starts with no number. */
static int wp_parse_int(const char *s, int dflt) {
  int sign = 1, n = 0;

  while (hts_isspace((unsigned char) *s))
    s++;
  if (*s == '-' || *s == '+')
    sign = *s++ == '-' ? -1 : 1;
  if (!hts_isdigit((unsigned char) *s))
    return dflt;
  for (; hts_isdigit((unsigned char) *s); s++) {
    const int d = *s - '0';

    n = n <= (INT_MAX - d) / 10 ? n * 10 + d : INT_MAX;
  }
  return sign * n;
}

/* WinHTTrack's profile_decode(): its own five escapes, any other one a space.
 */
static void wp_decode(const char *from, String *out) {
  size_t j = 0;

  while (from[j] != '\0') {
    if (from[j] != '%') {
      StringAddchar(*out, from[j++]);
    } else if (from[j + 1] == '%') {
      StringAddchar(*out, '%');
      j += 2;
    } else if (from[j + 1] == '\0' || from[j + 2] == '\0') {
      StringAddchar(*out, ' ');
      break;
    } else {
      const char *const e = &from[j + 1];

      StringAddchar(*out, strncmp(e, "0d", 2) == 0   ? '\r'
                          : strncmp(e, "0a", 2) == 0 ? '\n'
                          : strncmp(e, "09", 2) == 0 ? '\t'
                          : strncmp(e, "3d", 2) == 0 ? '='
                                                     : ' ');
      j += 3;
    }
  }
}

/* Mark KEY's row read and return it, or -1 after failing the whole call: the
   code naming a key the table lacks is how the two would drift apart. */
static int wp_use(wp_ctx *c, const char *key) {
  const int row = wp_find(hts_span_of(key));

  if (row < 0)
    c->failed = HTS_TRUE;
  else if (c->used != NULL)
    c->used[row] = HTS_TRUE;
  return row;
}

/* KEY's decoded value, or the table's default when the file lacks it. */
static void wp_text(wp_ctx *c, const char *key, String *out) {
  const int row = wp_use(c, key);

  StringClear(*out);
  if (row < 0)
    return;
  if (c->raw[row] == NULL) {
    if (strcmp(winprofile_keys[row].default_state, "agreed") == 0)
      StringCat(*out, winprofile_keys[row].default_value);
    return;
  }
  wp_decode(c->raw[row], out);
#ifdef _WIN32
  if (StringLength(*out) != 0 &&
      !(c->charset != NULL && (hts_streq_ci(c->charset, "UTF-8") ||
                               hts_streq_ci(c->charset, "utf8")))) {
    char *u =
        hts_convertStringSystemToUTF8(StringBuff(*out), StringLength(*out));

    if (u != NULL) {
      StringClear(*out);
      StringCat(*out, u);
      freet(u);
    }
  }
#endif
}

/* KEY as a number, its default when absent or unreadable, and a list index
   outside the table's range read as the default, as winprofileListValue(). */
static int wp_int(wp_ctx *c, const char *key) {
  const int row = wp_use(c, key);
  const winprofile_key_t *r;
  int dflt, v;

  if (row < 0)
    return 0;
  r = &winprofile_keys[row];
  dflt = wp_parse_int(r->default_value, 0);
  v = c->raw[row] != NULL ? wp_parse_int(c->raw[row], dflt) : dflt;
  if (strncmp(r->kind, "list:", 5) == 0) {
    const char *const sep = strchr(r->kind + 5, ':');
    const int base = wp_parse_int(r->kind + 5, 0);
    const int count = sep != NULL ? wp_parse_int(sep + 1, 0) : 0;

    if (v < base || v - base >= count)
      v = dflt;
  }
  return v;
}

/* Rewrite S as the engine reads it, after cmdl_clean_word(). */
static void wp_clean_in_place(String *s) {
  if (StringBuffRW(*s) != NULL) {
    cmdl_clean_word(StringBuffRW(*s));
    StringSetLength(*s, -1);
  }
}

static void wp_push(wp_ctx *c, wp_words *a, const char *w) {
  char *copy = wp_dup(c, hts_span_of(w));

  if (copy != NULL && !TypedArrayPush(*a, copy)) {
    freet(copy);
    c->failed = HTS_TRUE;
  }
}

static void wp_word(wp_ctx *c, const char *w) { wp_push(c, &c->words, w); }

/* Record W, a refused scan-rule word or host-alias rule, when asked to. */
static void wp_drop(wp_ctx *c, const char *w) {
  if (c->want_dropped)
    wp_push(c, &c->dropped, w);
}

/* Put W into OUT as the engine reads it, after cmdl_clean_word(). */
static void wp_clean(const char *w, String *out) {
  StringCopy(*out, w);
  wp_clean_in_place(out);
}

/* Push the option W when the command line takes it. */
static hts_boolean wp_opt(wp_ctx *c, const char *w) {
  if (hts_check_option(w) != HTS_LIVE_OK)
    return HTS_FALSE;
  wp_word(c, w);
  return HTS_TRUE;
}

/* Push the flag W, unless it is empty or the command line refuses it. */
static void wp_flag(wp_ctx *c, const char *w) {
  if (w[0] != '\0')
    (void) !wp_opt(c, w); /* a refused flag is dropped */
}

/* Is V free of control bytes, and of spaces unless SPACES is set? */
static hts_boolean wp_printable(const char *v, hts_boolean spaces) {
  for (; *v != '\0'; v++)
    if ((unsigned char) *v < ' ' || (*v == ' ' && !spaces))
      return HTS_FALSE;
  return HTS_TRUE;
}

/* The compact flags taking a number glued to them, and the engine's cap. A
   rate also takes a decimal part. */
static const struct {
  const char *flag;
  const char *key;
  LLint max;
  hts_boolean rate;
} wp_glue[] = {
    {"-r", "Depth", INT_MAX - 1, HTS_FALSE},
    {"-%e", "ExtDepth", INT_MAX, HTS_FALSE},
    {"-M", "MaxAll", INT64_MAX, HTS_FALSE},
    {"-G", "MaxWait", INT64_MAX, HTS_FALSE},
    {"-c", "Sockets", INT_MAX, HTS_FALSE},
    {"-T", "TimeOut", INT_MAX, HTS_FALSE},
    {"-J", "RateOut", INT_MAX, HTS_FALSE},
    {"-R", "Retry", INT_MAX, HTS_FALSE},
    {"-E", "MaxTime", INT_MAX, HTS_FALSE},
    {"-A", "MaxRate", INT_MAX, HTS_FALSE},
    {"-%c", "MaxConn", INT_MAX, HTS_TRUE},
    {"-#L", "MaxLinks", INT_MAX, HTS_FALSE},
};

#define WP_GLUE_COUNT ((int) (sizeof(wp_glue) / sizeof(wp_glue[0])))

/* Append V to OUT when it is digits, capped at MAX, or a RATE, capped at the
   engine's FLT_MAX. */
static hts_boolean wp_glue_number(hts_span v, LLint max, hts_boolean rate,
                                  String *out) {
  hts_span whole = v, frac = hts_span_of("");
  const hts_boolean dot = rate && hts_span_split(v, '.', &whole, &frac);
  const size_t start = StringLength(*out);
  double r;
  LLint n;

  if ((dot && (frac.len == 0 || !hts_span_is_digits(frac))) ||
      !hts_span_is_digits(whole))
    return HTS_FALSE;
  if (!rate) {
    if (!hts_span_parse_llint(whole, 0, max, &n))
      n = max;
    StringCatPrintf(*out, LLintP, n);
    return HTS_TRUE;
  }
  while (whole.len > 1 && whole.p[0] == '0')
    whole = hts_span_skip(whole, 1);
  StringCatSpan(out, whole);
  if (dot) {
    StringAddchar(*out, '.');
    StringCatSpan(out, frac);
  }
  if (optrate_read(StringBuff(*out) + start, &r) !=
          (size_t) StringLength(*out) - start ||
      r < 0) {
    /* digits the engine refuses can only be past FLT_MAX */
    StringSetLength(*out, (int) start);
    StringCatPrintf(*out, "%.0f", (double) FLT_MAX);
  }
  return HTS_TRUE;
}

/* Push row G's flag glued to its key's value, read as a number. */
static void wp_glued(wp_ctx *c, int g) {
  String v = STRING_EMPTY, w = STRING_EMPTY;

  wp_text(c, wp_glue[g].key, &v);
  StringCat(w, wp_glue[g].flag);
  if (StringLength(v) != 0 &&
      wp_glue_number(
          hts_span_trim(hts_span_at(StringBuff(v), StringLength(v)), " ", " "),
          wp_glue[g].max, wp_glue[g].rate, &w))
    wp_flag(c, StringBuff(w));
  StringFree(v);
  StringFree(w);
}

/* Push the wp_glue row of FLAG. */
static void wp_glued_flag(wp_ctx *c, const char *flag) {
  int g;

  for (g = 0; g < WP_GLUE_COUNT; g++)
    if (strcmp(wp_glue[g].flag, flag) == 0) {
      wp_glued(c, g);
      return;
    }
  c->failed = HTS_TRUE;
}

/* Does V start with -- or -#, which the engine acts on even as a value? */
static hts_boolean wp_prescanned(const char *v) {
  while (*v == ' ')
    v++;
  return v[0] == '-' && (v[1] == '-' || v[1] == '#');
}

/* May V follow an option as its value? It must be shorter than CAP and hold
   no control byte, which would split a header. */
static hts_boolean wp_value_ok(const char *v, size_t cap) {
  return v != NULL && v[0] != '\0' && strlen(v) < cap &&
         wp_printable(v, HTS_TRUE) && !wp_prescanned(v);
}

/* Does the command line take OPT with V as its value? A V starting with '-'
   passes unless it names an option, as hts_check_argv() rules. */
static hts_boolean wp_value_taken(const char *opt, const char *v) {
  String o = STRING_EMPTY, val = STRING_EMPTY;
  hts_boolean taken;

  StringCat(o, opt);
  StringCat(val, v);
  {
    char *words[] = {wp_prog, StringBuffRW(o), StringBuffRW(val)};

    taken = hts_check_argv(3, words, NULL) == HTS_LIVE_OK;
  }
  StringFree(o);
  StringFree(val);
  return taken;
}

/* Push OPT then V as the engine reads it, when it takes that value. */
static hts_boolean wp_pair(wp_ctx *c, const char *opt, const char *v,
                           size_t cap) {
  String cv = STRING_EMPTY;
  hts_boolean ok;

  wp_clean(v != NULL ? v : "", &cv);
  /* (none) cleans to the empty value, which unsets OPT */
  ok = wp_value_ok(v, cap) &&
       (StringLength(cv) == 0 || wp_value_ok(StringBuff(cv), cap)) &&
       wp_value_taken(opt, StringBuff(cv));
  if (ok) {
    wp_word(c, opt);
    wp_word(c, StringBuff(cv));
  }
  StringFree(cv);
  return ok;
}

/* Push KEY's value after OPT. */
static void wp_keyed(wp_ctx *c, const char *opt, const char *key, size_t cap) {
  String v = STRING_EMPTY;

  wp_text(c, key, &v);
  wp_pair(c, opt, StringBuff(v), cap);
  StringFree(v);
}

/* Push OPT then V once "OPT=V" passes the command line's range check. */
static void wp_checked(wp_ctx *c, const char *opt, const char *v) {
  String w = STRING_EMPTY, cv = STRING_EMPTY;

  wp_clean(v, &cv);
  StringCat(w, opt);
  StringCat(w, "=");
  StringCat(w, StringBuff(cv));
  if (wp_value_ok(v, HTS_CDLMAXSIZE) &&
      wp_value_ok(StringBuff(cv), HTS_CDLMAXSIZE) &&
      hts_check_option(StringBuff(w)) == HTS_LIVE_OK) {
    wp_word(c, opt);
    wp_word(c, StringBuff(cv));
  }
  StringFree(w);
  StringFree(cv);
}

static hts_boolean wp_set(wp_ctx *c, const char *key) {
  return wp_int(c, key) != 0;
}

/* Push the flag KEY's box sends, ticked or not. */
static void wp_box(wp_ctx *c, const char *key) {
  const hts_boolean set = wp_set(c, key);
  const int row = wp_find(hts_span_of(key));

  if (row >= 0)
    wp_flag(c,
            set ? winprofile_keys[row].flag_on : winprofile_keys[row].flag_off);
}

/* Push the INDEX-th of the N FLAGS, nothing when it has none or it is empty. */
static void wp_ladder(wp_ctx *c, int index, const char *const *flags, int n) {
  if (index >= 0 && index < n)
    wp_flag(c, flags[index]);
}

/* Put S into OUT with its outer blanks cut. */
static void wp_trimmed(const String *s, String *out) {
  StringCopySpan(out,
                 hts_span_trim(hts_span_at(StringBuff(*s), StringLength(*s)),
                               " \t\r\n", " \t\r\n"));
}

/* S as a whole number in [MIN, MAX]. */
static hts_boolean wp_number(const String *s, LLint min, LLint max) {
  LLint n;

  return hts_span_parse_llint(hts_span_at(StringBuff(*s), StringLength(*s)),
                              min, max, &n);
}

/* Put KEY's value into OUT with its outer blanks cut. */
static void wp_text_trimmed(wp_ctx *c, const char *key, String *out) {
  String v = STRING_EMPTY;

  wp_text(c, key, &v);
  wp_trimmed(&v, out);
  StringFree(v);
}

/* Is NAME a bare file name, which the engine puts in the mirror folder? A
   separator would open it from the current folder, a ':' a drive or stream. */
static hts_boolean wp_warc_name_ok(const char *name) {
  return name[0] != '\0' && strpbrk(name, "/\\:") == NULL;
}

static hts_boolean wp_url_ok(const char *w);

/* The WARC group, the sitemap and single-file, each gated by its box. */
static void wp_gated(wp_ctx *c) {
  String v = STRING_EMPTY, t = STRING_EMPTY;

  wp_box(c, "Warc");
  wp_text_trimmed(c, "WarcFile", &t);
  /* judge the name the engine will read, (none) being no name */
  wp_clean_in_place(&t);
  if (wp_set(c, "Warc") && wp_warc_name_ok(StringBuff(t)))
    wp_pair(c, "--warc-file", StringBuff(t), HTS_CDLMAXSIZE);
  StringClear(t);
  /* Both are read even when Warc is off, so the table check counts them. */
  if (wp_set(c, "WarcCdx") && wp_set(c, "Warc"))
    wp_box(c, "WarcCdx");
  if (wp_set(c, "Wacz") && wp_set(c, "Warc"))
    wp_box(c, "Wacz");
  wp_text_trimmed(c, "WarcMaxSize", &t);
  if (wp_set(c, "Warc") && wp_number(&t, 1, INT64_MAX))
    wp_checked(c, "--warc-max-size", StringBuff(t));

  wp_text(c, "SitemapUrl", &v);
  wp_trimmed(&v, &t);
  wp_clean_in_place(&t);
  /* WinHTTrack's isEngineArgument() also sends a '-' address as --sitemap */
  if (wp_set(c, "Sitemap") &&
      (StringLength(t) == 0 || StringBuff(t)[0] == '-' ||
       !wp_url_ok(StringBuff(t)) ||
       !wp_pair(c, "--sitemap-url", StringBuff(t), HTS_URLMAXSIZE)))
    wp_flag(c, "--sitemap");

  wp_text(c, "SingleFileMaxSize", &v);
  wp_trimmed(&v, &t);
  if (wp_set(c, "SingleFile")) {
    wp_flag(c, "--single-file");
    if (wp_number(&t, 1, INT64_MAX))
      wp_checked(c, "--single-file-max-size", StringBuff(t));
  }
  StringFree(v);
  StringFree(t);
}

/* Push KEY's trimmed Accept value, after "KIND=" unless KIND is NULL. The
   default row refuses a value starting with a kind and '=', which the engine
   would file under that kind. */
static void wp_accept_row(wp_ctx *c, const char *key, const char *kind) {
  const char *const *kinds = hts_accept_kinds();
  String v = STRING_EMPTY, t = STRING_EMPTY, w = STRING_EMPTY;
  const char *eq;
  hts_boolean ok;
  int k;

  wp_text(c, key, &v);
  wp_trimmed(&v, &t);
  ok = wp_value_ok(StringBuff(t), HTS_ACCEPT_MAXSIZE);
  eq = ok ? strchr(StringBuff(t), '=') : NULL;
  for (k = 0; kind == NULL && eq != NULL && kinds[k] != NULL; k++)
    if (hts_span_eq(hts_span_between(StringBuff(t), eq), hts_span_of(kinds[k])))
      ok = HTS_FALSE;
  if (kind != NULL) {
    StringCat(w, kind);
    StringCat(w, "=");
  }
  StringCat(w, StringBuff(t));
  if (ok)
    wp_pair(c, "--accept", StringBuff(w), HTS_CDLMAXSIZE);
  StringFree(v);
  StringFree(t);
  StringFree(w);
}

static void wp_accept(wp_ctx *c) {
  const char *const *kinds = hts_accept_kinds();
  String key = STRING_EMPTY;
  int k;

  wp_accept_row(c, "AcceptDefault", NULL);
  for (k = 0; kinds[k] != NULL; k++) {
    StringClear(key);
    StringCat(key, "Accept");
    StringAddchar(key, (char) hts_toupper((unsigned char) kinds[k][0]));
    StringCat(key, kinds[k] + 1);
    wp_accept_row(c, StringBuff(key), kinds[k]);
  }
  StringFree(key);
}

/* One -%X per non-blank line, as splitLinesInArray(). */
static void wp_headers(wp_ctx *c) {
  String v = STRING_EMPTY, line = STRING_EMPTY;
  hts_span rest;

  wp_text(c, "OtherHeaders", &v);
  rest = hts_span_at(StringBuff(v), StringLength(v));
  while (rest.len != 0) {
    const hts_span l =
        hts_span_trim(hts_span_take_until(&rest, "\n"), " \t\r\n", " \t\r\n");

    rest = hts_span_skip(rest, 1);
    StringCopySpan(&line, l);
    wp_pair(c, "-%X", StringBuff(line), HTS_CDLMAXSIZE);
  }
  StringFree(v);
  StringFree(line);
}

static void wp_proxy(wp_ctx *c) {
  static const char *const schemes[] = {"", "socks5://", "connect://"};
  String host = STRING_EMPTY, port = STRING_EMPTY, w = STRING_EMPTY;
  const int type = wp_int(c, "ProxyType");

  wp_text_trimmed(c, "Proxy", &host);
  wp_text_trimmed(c, "Port", &port);
  if (StringLength(host) != 0) {
    const char *const h = StringBuff(host);
    const char *const colon = strchr(h, ':');

    /* a "scheme://" in Proxy wins: socks5h:// must keep DNS on the proxy */
    if (colon == NULL || strncmp(colon, "://", 3) != 0 ||
        !(hts_proxy_is_socks(h) || hts_proxy_is_connect(h) ||
          hts_starts_with_ci(h, "http:")))
      StringCat(w, type >= 0 && type < 3 ? schemes[type] : "");
    StringCat(w, StringBuff(host));
    StringCat(w, ":");
    StringCat(w, StringBuff(port) != NULL ? StringBuff(port) : "");
    if (!wp_pair(c, "-P", StringBuff(w), HTS_CDLMAXSIZE))
      c->failed = HTS_TRUE;
  }
  StringFree(host);
  StringFree(port);
  StringFree(w);
}

/* Does the option W take NEXT, the word after it, as its value? */
static hts_boolean wp_takes_value(char *w, char *next) {
  static char num_value[] = "1", text_value[] = "x";
  char *alone[] = {wp_prog, w};
  char *taken[] = {wp_prog, w, next};
  char *num[] = {wp_prog, w, num_value};
  char *text[] = {wp_prog, w, text_value};

  /* a lone + or - only marks the next word as a rule or a URL */
  return w[1] != '\0' && hts_check_argv(2, alone, NULL) != HTS_LIVE_OK &&
         (hts_check_argv(3, taken, NULL) == HTS_LIVE_OK ||
          hts_check_argv(3, num, NULL) == HTS_LIVE_OK ||
          hts_check_argv(3, text, NULL) == HTS_LIVE_OK);
}

/* Would the engine read W as an option rather than as a scan rule or a URL? */
static hts_boolean wp_is_option(const char *w) {
  return (w[0] == '+' && w[1] == '\0') ||
         (w[0] == '-' &&
          (w[1] == '\0' || w[1] == '-' || hts_rule_would_be_read_as_opt(w)));
}

/* Does D hold a "file:" no letter or digit sticks to? The engine reads one
   behind a '#' or a space as a local file. */
static hts_boolean wp_has_file_scheme(const char *d) {
  const char *f;

  for (f = d; (f = strstrcase(f, "file:")) != NULL; f++)
    if (f == d || !hts_isalnum((unsigned char) f[-1]))
      return HTS_TRUE;
  return HTS_FALSE;
}

/* Does D, an address with no scheme, carry a login, which the engine reads
   up to the last '@' before the path? */
static hts_boolean wp_bare_login(const char *d) {
  return hts_userinfo_end(d, "/") != NULL;
}

/* Where does the run of letters that starts W, its scheme if any, end? */
static const char *wp_scheme_end(const char *w) {
  while (hts_isalpha((unsigned char) *w))
    w++;
  return w;
}

/* Is the decoded address D free of '@', posts, bundles and non-web schemes?
   WEB_ONLY also refuses a local file and any scheme but the web's. RAW also
   refuses a control byte: the engine keeps an escaped one escaped. */
static hts_boolean wp_decoded_address_ok(const char *d, hts_boolean web_only,
                                         hts_boolean raw) {
  static const char *const web[] = {HTS_SPAN_WORDS("http", "https", "ftp")};
  hts_boolean behind = HTS_FALSE;

  if (raw && !wp_printable(d, HTS_TRUE))
    return HTS_FALSE;
  /* a decoded control byte must not hide an '@' or a scheme from the tests */
  while (*d != '\0' && (unsigned char) *d <= ' ')
    d++;
  if (*d == '@' || (web_only && wp_has_file_scheme(d)) ||
      strstrcase(d, POSTTOK) != NULL ||
      strstrcase(d, HTS_BUNDLE_SUFFIX) != NULL)
    return HTS_FALSE;
  if (!web_only)
    return HTS_TRUE;
  for (;;) {
    const char *const from = d + strspn(d, "/\\");
    const char *const a = wp_scheme_end(from);
    hts_span scheme;

    if (*a != ':')
      return behind || !wp_bare_login(from);
    scheme = hts_span_between(from, a);
    if (hts_span_eq_ci(scheme, hts_span_of("file")))
      return HTS_FALSE;
    if (hts_span_index_ci(scheme, web) < 0) {
      const hts_span rest = hts_span_of(a + 1);
      const hts_span port =
          hts_span_at(rest.p, hts_span_find_any(rest, "/\\?#"));

      /* "user:pw@" or "host:port" behind a scheme */
      if (behind)
        return HTS_TRUE;
      return hts_span_is_digits(port) && !wp_bare_login(from);
    }
    /* the engine reads "http:u@h", with no "//", as a login */
    behind = strncmp(a + 1, "//", 2) == 0;
    d = a + 1;
  }
}

/* Does OK pass W and each decoding of it, entities then %XX escapes, until
   it stops changing? ROUND is 0 for W itself. */
static hts_boolean wp_decode_until_stable(
    const char *w, hts_boolean (*ok)(const char *text, int round, void *ctx),
    void *ctx) {
  char a[HTS_CDLMAXSIZE], b[HTS_CDLMAXSIZE], d[HTS_CDLMAXSIZE];
  int round;

  if (strlen(w) >= sizeof(a))
    return HTS_FALSE;
  strcpybuff(a, w);
  /* no one types an address still changing after eight decodings */
  for (round = 0; round < 8; round++) {
    /* a decoded NUL would hide the rest of the word from OK */
    if (!ok(a, round, ctx) || hts_unescapeEntities(a, HTS_BUF(b)) != 0 ||
        strstr(b, "%00") != NULL)
      return HTS_FALSE;
    unescape_http(d, sizeof(d), b);
    if (strcmp(a, d) == 0)
      return HTS_TRUE;
    strcpybuff(a, d);
  }
  return HTS_FALSE;
}

static hts_boolean wp_round_address_ok(const char *text, int round,
                                       void *web_only) {
  return wp_decoded_address_ok(text, *(const hts_boolean *) web_only,
                               round == 0);
}

/* Is the address W safe however many times the engine decodes it? */
static hts_boolean wp_url_check(const char *w, hts_boolean web_only) {
  return wp_decode_until_stable(w, wp_round_address_ok, &web_only);
}

static hts_boolean wp_url_ok(const char *w) {
  return wp_url_check(w, HTS_TRUE);
}

/* Does U read the same once its entities are decoded? */
static hts_boolean wp_entities_decode_to_itself(const char *u) {
  char b[HTS_CDLMAXSIZE];

  return hts_unescapeEntities(u, HTS_BUF(b)) == 0 && strcmp(u, b) == 0;
}

/* Is W free of '@' and '%' before the path? The engine reads a login up to
   the last '@' before the first '/', so a word with no "scheme://" has no
   path here. */
static hts_boolean wp_host_part_plain(const char *w) {
  const char *const p = wp_scheme_end(w);
  const char *slash;

  slash = p != w && strncmp(p, "://", 3) == 0 ? strchr(p + 3, '/') : NULL;
  return strcspn(w, "@%") >= (slash != NULL ? (size_t) (slash - w) : strlen(w));
}

/* A decoded '#' could hide a second bundle marker. */
static hts_boolean wp_round_no_hash(const char *text, int round, void *ctx) {
  (void) round;
  (void) ctx;
  return strchr(text, '#') == NULL;
}

/* Does W, if it starts with a scheme, follow it with "//"? The engine reads
   "http:8080" as the host http. */
static hts_boolean wp_scheme_slashes(const char *w) {
  const char *const p = wp_scheme_end(w);

  return p == w || *p != ':' || strncmp(p, "://", 3) == 0;
}

/* Is W an address wp_url_ok() passes, ending in the login bundle named after
   the host the engine scopes it to, or the name browser login gives it? No
   escape or '@' may move that host. */
static hts_boolean wp_bundle_ok(const char *w) {
  const char *const at = strstrcase(w, HTS_BUNDLE_SUFFIX);
  const char *const given = at != NULL ? at + strlen(HTS_BUNDLE_SUFFIX) : NULL;
  char url[HTS_CDLMAXSIZE], host[HTS_URLMAXSIZE], name[HTS_BUNDLE_NAME_MAX],
      reg[HTS_BUNDLE_NAME_MAX];

  /* '&' may stay in a query when no entity decodes */
  return at != NULL && wp_scheme_slashes(w) && wp_host_part_plain(w) &&
         hts_buf_put_span(HTS_BUF(url), hts_span_between(w, at)) &&
         wp_entities_decode_to_itself(url) &&
         wp_decode_until_stable(url, wp_round_no_hash, NULL) &&
         cookie_url_host(url, HTS_BUF(host)) &&
         /* bundle _con.com belongs to con.com, never to host _con.com */
         (hts_streq_ci(host, hts_bundle_name_unescaped(given)) ||
          (hts_bundle_default_name(url, HTS_BUF(name)) == NULL &&
           hts_streq_ci(name, given) &&
           /* else "www.10.0.0.1" would pass as 10.0.0.1 */
           hts_streq_ci(
               hts_bundle_name_unescaped(name),
               hts_registrable_domain(host, reg, sizeof(reg)) ? reg : host))) &&
         wp_url_ok(url);
}

/* May W, a filter word, go on the command line? A rule may, and an address
   that wp_url_check() or wp_bundle_ok() passes. */
static hts_boolean wp_address_check(const char *w, hts_boolean web_only) {
  if (wp_prescanned(w))
    return HTS_FALSE;
  /* the engine splits rules on control bytes, so one could hide a seed */
  if (w[0] == '+' || w[0] == '-')
    return wp_printable(w, HTS_TRUE);
  if (strstrcase(w, HTS_BUNDLE_SUFFIX) != NULL)
    return wp_bundle_ok(w);
  return wp_url_check(w, web_only);
}

static hts_boolean wp_address_ok(const char *w) {
  return wp_address_check(w, HTS_TRUE);
}

hts_boolean hts_word_printable(const char *w) {
  return wp_printable(w, HTS_TRUE);
}

hts_boolean hts_words_address_ok(const char *w) {
  /* a login bundle only on the URL it is named after, never in a filter */
  if (strstrcase(w, HTS_BUNDLE_SUFFIX) != NULL)
    return hts_word_names_bundle(w) && wp_address_check(w, HTS_TRUE);
  return wp_address_check(w, HTS_FALSE);
}

/* hts_scan_token() over KEY's value: each --host-alias rule, glued across a
   ',' or '=' as splitRulesInArray() does, or each filter rule. */
static void wp_tokens(wp_ctx *c, const char *key, hts_boolean alias) {
  String v = STRING_EMPTY, rule = STRING_EMPTY, option = STRING_EMPTY;
  char *scratch, *cur;

  wp_text(c, key, &v);
  if (StringLength(v) == 0 ||
      (scratch = (char *) malloct(StringLength(v) + 1)) == NULL) {
    c->failed = c->failed || StringLength(v) != 0;
    StringFree(v);
    return;
  }
  cur = StringBuffRW(v);
  while (*cur != '\0') {
    StringClear(rule);
    do {
      (void) !hts_scan_token(&cur, scratch, StringLength(v) + 1);
      StringCat(rule, scratch);
    } while (alias && *cur != '\0' &&
             (*cur == ',' || *cur == '=' ||
              (StringLength(rule) != 0 &&
               (StringRight(rule, 1) == ',' || StringRight(rule, 1) == '='))));
    if (StringLength(rule) == 0)
      continue;
    /* judge the word the engine will read, -&c1.0V being -%c1.0V */
    wp_clean_in_place(&rule);
    if (alias) {
      /* report a refused rule, as a refused scan word is; (none) is no rule */
      if (StringLength(rule) != 0 &&
          (!hts_host_alias_rule_ok(StringBuff(rule)) ||
           !wp_pair(c, "--host-alias", StringBuff(rule), HTS_URLMAXSIZE)))
        wp_drop(c, StringBuff(rule));
    } else {
      /* a dropped option takes its value, and any bare word after it */
      const hts_boolean value =
          StringLength(option) != 0 &&
          ((StringBuff(rule)[0] != '+' && StringBuff(rule)[0] != '-') ||
           wp_takes_value(StringBuffRW(option), StringBuffRW(rule)));

      StringClear(option);
      /* (none) is a value, or else an empty word the engine skips */
      if (value) {
        wp_drop(c, scratch);
        continue;
      }
      if (StringLength(rule) == 0)
        continue;
      /* Unlike WinHTTrack, which passes an option typed here through. */
      if (wp_is_option(StringBuff(rule))) {
        StringCopy(option, StringBuff(rule));
        wp_drop(c, scratch);
      } else if (wp_address_ok(StringBuff(rule)) &&
                 hts_check_option(StringBuff(rule)) == HTS_LIVE_OK) {
        wp_word(c, StringBuff(rule));
      } else {
        wp_drop(c, scratch);
      }
    }
  }
  freet(scratch);
  StringFree(v);
  StringFree(rule);
  StringFree(option);
}

/* Push each --assume pair, its halves trimmed so " php " names php. A pair
   missing a half is skipped. */
static void wp_mime(wp_ctx *c) {
  String key = STRING_EMPTY, ext = STRING_EMPTY, mime = STRING_EMPTY,
         w = STRING_EMPTY;
  int i;

  for (i = 1; i <= 8; i++) {
    StringClear(key);
    StringSprintf(key, "MIMEDefsExt%d", i);
    wp_text_trimmed(c, StringBuff(key), &ext);
    StringClear(key);
    StringSprintf(key, "MIMEDefsMime%d", i);
    wp_text_trimmed(c, StringBuff(key), &mime);
    if (StringLength(ext) == 0 || StringLength(mime) == 0)
      continue;
    StringClear(w);
    StringCat(w, StringBuff(ext));
    StringCat(w, "=");
    StringCat(w, StringBuff(mime));
    wp_pair(c, "--assume", StringBuff(w), HTS_CDLMAXSIZE);
  }
  StringFree(key);
  StringFree(ext);
  StringFree(mime);
  StringFree(w);
}

static const char *const wp_robots[] = {"-s0", "-s1", "-s2"};
static const char *const wp_checktype[] = {"-u0", "-u1", "-u2"};
static const char *const wp_logtype[] = {"", "-z", "-Z"};
static const char *const wp_build[] = {
    "-N0",   "-N1",   "-N2",   "-N3",   "-N4",   "-N5",  "-N100",
    "-N101", "-N102", "-N103", "-N104", "-N105", "-N99", "-N199"};
static const char *const wp_scan[] = {"-p0", "-p1", "-p2", "-p3", "-p7"};
static const char *const wp_travel[] = {"-S", "-D", "-U", "-B"};
static const char *const wp_travel2[] = {"-a", "-d", "-l", "-e"};
static const char *const wp_links[] = {"-K0", "-K", "-K3", "-K4"};
/* In both lists, entry 0 sends nothing and keeps the engine default. */
static const char *const wp_ipversion[] = {"", "--protocol=4", "--protocol=6"};
static const char *const wp_mptcp[] = {"", "--mptcp", "--mptcp=0"};
/* No "off" entry, so a profile cannot lift the CLI's write confinement. */
static const char *const wp_sandbox[] = {"", "--sandbox"};
/* Entry 1 is the engine default: wait for the type, but not on updates. */
static const char *const wp_typecheck[] = {"-%N0", "", "-%D0"};

/* Append V to W as a -m number, an empty one as 0. */
static hts_boolean wp_files_number(hts_span v, String *w) {
  v = hts_span_trim(v, " ", " ");
  return wp_glue_number(v.len != 0 ? v : hts_span_of("0"), INT64_MAX, HTS_FALSE,
                        w);
}

/* Append "-mN,M" to W from the MaxOther and MaxHtml values. */
static hts_boolean wp_max_files(hts_span other, hts_span html, String *w) {
  StringCat(*w, "-m");
  if (!wp_files_number(other, w))
    return HTS_FALSE;
  StringAddchar(*w, ',');
  return wp_files_number(html, w);
}

/* WinHTTrack's compacted first word, one flag per word here. */
static void wp_compact(wp_ctx *c) {
  String v = STRING_EMPTY, h = STRING_EMPTY, w = STRING_EMPTY;
  int dos, i, buildno, primary, host;

  wp_glued_flag(c, "-r");
  wp_glued_flag(c, "-%e");
  wp_box(c, "Cache");
  wp_box(c, "NoRecatch");
  wp_box(c, "Test");
  wp_box(c, "ParseAll");
  wp_box(c, "Near");
  wp_box(c, "NoExternalPages");
  wp_box(c, "NoPurgeOldFiles");
  wp_box(c, "NoPwdInPages");
  wp_box(c, "NoQueryStrings");
  wp_ladder(c, wp_int(c, "FollowRobotsTxt"), wp_robots, 3);
  wp_box(c, "Cookies");
  wp_ladder(c, wp_int(c, "CheckType"), wp_checktype, 3);
  wp_box(c, "ParseJava");
  wp_box(c, "StoreAllInCache");
  wp_ladder(c, wp_int(c, "LogType"), wp_logtype, 3);
  wp_box(c, "DebugMode");
  wp_box(c, "HTTP10");
  wp_box(c, "TolerantRequests");
  wp_box(c, "UpdateHack");
  wp_box(c, "URLHack");

  buildno = wp_int(c, "Build");
  wp_text(c, "BuildString", &v);
  wp_ladder(c, buildno, wp_build, WP_BUILD_USERDEF);
  if (buildno == WP_BUILD_USERDEF)
    wp_pair(c, "-N", StringBuff(v), HTS_USERDEF_MAXSIZE);

  dos = wp_int(c, "Dos");
  /* raw, as wp_set() would mark these read-only rows read */
  for (i = 0; i < WINPROFILE_KEY_COUNT; i++)
    if (strcmp(winprofile_keys[i].legacy_of, "Dos") == 0 && c->raw[i] != NULL &&
        wp_parse_int(c->raw[i], 0) != 0)
      dos |= 2;
  if ((dos & 1) != 0)
    wp_flag(c, "-L0");
  else if ((dos & 2) != 0)
    wp_flag(c, "-L2");
  wp_box(c, "Index");
  wp_box(c, "WordIndex");
  wp_box(c, "MailIndex");
  wp_box(c, "HTMLFirst");
  primary = wp_int(c, "PrimaryScan");
  if (!(primary == 3 && wp_set(c, "HTMLFirst")))
    wp_ladder(c, primary, wp_scan, 5);
  wp_ladder(c, wp_int(c, "Travel"), wp_travel, 4);
  wp_ladder(c, wp_int(c, "GlobalTravel"), wp_travel2, 4);
  wp_ladder(c, wp_int(c, "RewriteLinks"), wp_links, 4);

  wp_glued_flag(c, "-M");
  wp_glued_flag(c, "-G");
  wp_text(c, "MaxOther", &v);
  wp_text(c, "MaxHtml", &h);
  if (StringLength(v) != 0 || StringLength(h) != 0) {
    if (wp_max_files(hts_span_at(StringBuff(v), StringLength(v)),
                     hts_span_at(StringBuff(h), StringLength(h)), &w))
      wp_flag(c, StringBuff(w));
  }
  wp_glued_flag(c, "-c");
  wp_glued_flag(c, "-T");
  wp_glued_flag(c, "-J");
  wp_glued_flag(c, "-R");
  /* WinHTTrack sends both host boxes as one -H, their bits added. */
  host = (wp_set(c, "RemoveTimeout") ? 1 : 0) +
         (wp_set(c, "RemoveRateout") ? 2 : 0);
  if (host != 0) {
    StringClear(w);
    StringSprintf(w, "--host-control=%d", host);
    wp_flag(c, StringBuff(w));
  }
  wp_box(c, "KeepAlive");
  wp_box(c, "Log");
  wp_box(c, "NoErrorPages");
  wp_glued_flag(c, "-E");
  wp_glued_flag(c, "-A");
  wp_glued_flag(c, "-%c");
  wp_glued_flag(c, "-#L");
  wp_box(c, "UseHTTPProxyForFTP");
  StringFree(v);
  StringFree(h);
  StringFree(w);
}

/* The options HTTraQt adds, which WinHTTrack has no field for. */
static void wp_engine(wp_ctx *c) {
  String v = STRING_EMPTY;
  const int sandbox = wp_int(c, "Sandbox");

  /* Without the check the mirror would trust any certificate. */
  if (wp_set(c, "CheckCert") && !wp_opt(c, "--check-cert"))
    c->failed = HTS_TRUE;
  wp_box(c, "BrowserHeaders");
  wp_box(c, "Utf8Conversion");
  wp_box(c, "NoCompression");
  wp_text_trimmed(c, "FromEmail", &v);
  wp_pair(c, "--from", StringBuff(v), HTS_CDLMAXSIZE);
  wp_text_trimmed(c, "BindAddress", &v);
  wp_pair(c, "--bind", StringBuff(v), HTS_CDLMAXSIZE);
  wp_ladder(c, wp_int(c, "IPVersion"), wp_ipversion, 3);
  wp_ladder(c, wp_int(c, "Mptcp"), wp_mptcp, 3);
  wp_ladder(c, sandbox, wp_sandbox, 2);
  /* Read whatever Sandbox is, so the table check counts the row. */
  wp_text_trimmed(c, "SandboxRead", &v);
  /* Only the strict sandbox confines reads. */
  if (sandbox == 1)
    wp_pair(c, "--sandbox-read", StringBuff(v), HTS_CDLMAXSIZE);
  StringFree(v);
}

/* The words lance() adds after the compacted one. */
static void wp_args(wp_ctx *c) {
  String v = STRING_EMPTY, t = STRING_EMPTY;

  wp_gated(c);
  wp_box(c, "Changes");
  wp_box(c, "CleanUrls");
  wp_box(c, "KeepExtension");
  wp_box(c, "Manifest");
  wp_box(c, "Events");
  wp_ladder(c, wp_int(c, "TypeCheck"), wp_typecheck, 3);
  wp_keyed(c, "-F", "UserID", HTS_CDLMAXSIZE);
  wp_keyed(c, "-%F", "Footer", HTS_FOOTER_MAXSIZE);
  wp_keyed(c, "-%l", "AcceptLanguage", HTS_LANGISO_MAXSIZE);
  wp_keyed(c, "-%R", "DefaultReferer", HTS_REFERER_MAXSIZE);
  wp_accept(c);
  wp_headers(c);
  wp_proxy(c);
  wp_engine(c);
  /* Read only so the table check counts the row. */
  wp_text(c, "CookiesFile", &v);
  wp_text(c, "PauseFiles", &v);
  if (StringLength(v) != 0)
    wp_checked(c, "--pause", StringBuff(v));
  wp_text(c, "MaxRetryAfter", &v);
  wp_trimmed(&v, &t);
  if (wp_number(&t, 0, HTS_MAX_RETRY_AFTER_LIMIT))
    wp_checked(c, "--max-retry-after", StringBuff(t));
  wp_box(c, "KeepWww");
  wp_box(c, "KeepSlashes");
  wp_box(c, "KeepQueryOrder");
  wp_keyed(c, "--strip-query", "StripQuery", HTS_CDLMAXSIZE);
  wp_tokens(c, "HostAlias", HTS_TRUE);
  wp_tokens(c, "WildCardFilters", HTS_FALSE);
  wp_mime(c);
  /* Read so the table check counts it, though WinHTTrack sends no flag. */
  wp_text(c, "Category", &v);
  StringFree(v);
  StringFree(t);
}

/* The options taking the next word as their value. */
static const char *const wp_valued[] = {"-N",
                                        "-F",
                                        "-%F",
                                        "-%l",
                                        "-%R",
                                        "--accept",
                                        "-%X",
                                        "-P",
                                        "--pause",
                                        "--max-retry-after",
                                        "--strip-query",
                                        "--host-alias",
                                        "--assume",
                                        "--sitemap-url",
                                        "--single-file-max-size",
                                        "--warc-file",
                                        "--warc-max-size",
                                        "--from",
                                        "--bind",
                                        "--sandbox-read",
                                        NULL};

/* The flags sent alone, beside the table's and the ladders'. */
static const char *const wp_alone[] = {"-L0",
                                       "-L2",
                                       "--sitemap",
                                       "--single-file",
                                       "--host-control=1",
                                       "--host-control=2",
                                       "--host-control=3",
                                       NULL};

static hts_boolean wp_in(const char *w, const char *const *list, int n) {
  int i;

  for (i = 0; n < 0 ? list[i] != NULL : i < n; i++)
    if (strcmp(w, list[i]) == 0)
      return HTS_TRUE;
  return HTS_FALSE;
}

/* Is W a flag this file sends alone, its glued number included? */
static hts_boolean wp_flag_known(const char *w) {
  String num = STRING_EMPTY;
  hts_boolean ok = HTS_FALSE;
  int i;

  for (i = 0; i < WINPROFILE_KEY_COUNT && !ok; i++)
    ok = (winprofile_keys[i].flag_on[0] != '\0' &&
          strcmp(w, winprofile_keys[i].flag_on) == 0) ||
         (winprofile_keys[i].flag_off[0] != '\0' &&
          strcmp(w, winprofile_keys[i].flag_off) == 0);
  ok = ok || wp_in(w, wp_alone, -1) || wp_in(w, wp_robots, 3) ||
       wp_in(w, wp_checktype, 3) || wp_in(w, wp_logtype + 1, 2) ||
       wp_in(w, wp_build, WP_BUILD_USERDEF) || wp_in(w, wp_scan, 5) ||
       wp_in(w, wp_travel, 4) || wp_in(w, wp_travel2, 4) ||
       wp_in(w, wp_links, 4) || wp_in(w, wp_ipversion + 1, 2) ||
       wp_in(w, wp_mptcp + 1, 2) || wp_in(w, wp_sandbox + 1, 1) ||
       wp_in(w, wp_typecheck, 3);
  /* a glued number must read back as the same word */
  for (i = 0; i < WP_GLUE_COUNT && !ok; i++) {
    const size_t len = strlen(wp_glue[i].flag);

    StringClear(num);
    StringCat(num, wp_glue[i].flag);
    ok = strncmp(w, wp_glue[i].flag, len) == 0 &&
         wp_glue_number(hts_span_of(w + len), wp_glue[i].max, wp_glue[i].rate,
                        &num) &&
         strcmp(w, StringBuff(num)) == 0;
  }
  if (!ok && strncmp(w, "-m", 2) == 0) {
    hts_span other, html;

    StringClear(num);
    ok = hts_span_split(hts_span_of(w + 2), ',', &other, &html) &&
         wp_max_files(other, html, &num) && strcmp(w, StringBuff(num)) == 0;
  }
  StringFree(num);
  return ok;
}

/* Is the word W, read as the engine reads it, one this file sends? Its value
   is VALUE when W takes one, which sets *TOOK. */
static hts_boolean wp_word_allowed(const char *w, const char *value,
                                   hts_boolean *took) {
  String cw = STRING_EMPTY, cv = STRING_EMPTY;
  hts_boolean ok;

  wp_clean(w, &cw);
  wp_clean(value != NULL ? value : "", &cv);
  *took = wp_in(StringBuff(cw), wp_valued, -1);
  if (*took)
    ok = value != NULL && !wp_prescanned(StringBuff(cv)) &&
         wp_value_taken(StringBuff(cw), StringBuff(cv)) &&
         (strcmp(StringBuff(cw), "--sitemap-url") != 0 ||
          (StringBuff(cv)[0] != '-' && wp_url_ok(StringBuff(cv)))) &&
         (strcmp(StringBuff(cw), "--warc-file") != 0 ||
          wp_warc_name_ok(StringBuff(cv)));
  else if (wp_is_option(StringBuff(cw)))
    ok = wp_flag_known(StringBuff(cw));
  else
    /* the engine reads \f and \v as a space, but no profile sends them */
    ok = StringLength(cw) != 0 && strpbrk(w, "\f\v") == NULL &&
         wp_address_ok(StringBuff(cw)) &&
         hts_check_option(StringBuff(cw)) == HTS_LIVE_OK;
  StringFree(cw);
  StringFree(cv);
  return ok;
}

/* An option that only passed hts_check_option() is refused here. */
HTSEXT_API hts_boolean hts_profile_words_safe(int n, const char *const *words,
                                              int *bad_index) {
  hts_boolean exposed = HTS_FALSE;
  int i, bundle = -1;

  if (bad_index != NULL)
    *bad_index = -1;
  if (n < 0)
    return HTS_FALSE;
  if (n > 0 && words == NULL) {
    if (bad_index != NULL)
      *bad_index = 0;
    return HTS_FALSE;
  }
  for (i = 0; i < n; i++) {
    hts_boolean took;

    if (!wp_word_allowed(words[i], i + 1 < n ? words[i + 1] : NULL, &took)) {
      if (bad_index != NULL)
        *bad_index = i;
      return HTS_FALSE;
    }
    if (optexposes_bundle(words[i]))
      exposed = HTS_TRUE;
    else if (bundle < 0 && hts_word_names_bundle(words[i]))
      bundle = i;
    if (took)
      i++;
  }
  /* the profile's proxy or Host header would see the login bundle */
  if (exposed && bundle >= 0) {
    if (bad_index != NULL)
      *bad_index = bundle;
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

HTSEXT_API void hts_winprofile_argv_free(char **argv) {
  size_t i;

  if (argv == NULL)
    return;
  for (i = 0; argv[i] != NULL; i++)
    freet(argv[i]);
  freet(argv);
}

/* Move the words of A into a NULL-terminated array, or free them and return
   NULL when FAILED is set or memory runs out. A is left empty. */
static char **wp_take(wp_words *a, hts_boolean failed) {
  const size_t n = TypedArraySize(*a);
  char **out = NULL;
  size_t i;

  if (!failed && n < (size_t) INT_MAX &&
      (out = (char **) malloct((n + 1) * sizeof(char *))) != NULL) {
    for (i = 0; i < n; i++)
      out[i] = TypedArrayNth(*a, i);
    out[n] = NULL;
  } else {
    for (i = 0; i < n; i++)
      freet(TypedArrayNth(*a, i));
  }
  TypedArrayFree(*a);
  return out;
}

char **hts_winprofile_argv_used(const char *text, size_t len, int *argc,
                                hts_boolean *used, char ***dropped) {
  wp_ctx c;
  char **argv = NULL;
  size_t i, n;

  if (dropped != NULL)
    *dropped = NULL;
  if (text == NULL)
    return NULL;
  memset(&c, 0, sizeof(c));
  c.used = used;
  c.want_dropped = dropped != NULL;
  wp_read_lines(&c, hts_span_at(text, len));
  wp_legacy(&c);
  wp_compact(&c);
  wp_args(&c);
  n = TypedArraySize(c.words);
  if (!c.failed && n < (size_t) INT_MAX &&
      (argv = (char **) malloct((n + 2) * sizeof(char *))) != NULL) {
    argv[0] = wp_prog;
    for (i = 0; i < n; i++)
      argv[i + 1] = TypedArrayNth(c.words, i);
    argv[n + 1] = NULL;
    /* Each word was checked alone, so a refusal here is a bug. */
    if (hts_profile_words_safe((int) n, (const char *const *) (argv + 1),
                               NULL) &&
        hts_check_argv((int) n + 1, argv, NULL) == HTS_LIVE_OK) {
      memmove(argv, argv + 1, (n + 1) * sizeof(char *));
    } else {
      freet(argv);
    }
  }
  if (argv == NULL) {
    for (i = 0; i < n; i++)
      freet(TypedArrayNth(c.words, i));
  }
  TypedArrayFree(c.words);
  if (dropped != NULL) {
    *dropped = wp_take(&c.dropped, argv == NULL);
    if (*dropped == NULL) {
      hts_winprofile_argv_free(argv);
      argv = NULL;
    }
  }
  if (argv != NULL && argc != NULL)
    *argc = (int) n;
  for (i = 0; i < WINPROFILE_KEY_COUNT; i++)
    freet(c.raw[i]);
  freet(c.charset);
  return argv;
}

HTSEXT_API char **hts_winprofile_argv(const char *text, size_t len, int *argc) {
  return hts_winprofile_argv_used(text, len, argc, NULL, NULL);
}

HTSEXT_API char **hts_winprofile_argv_dropped(const char *text, size_t len,
                                              int *argc, char ***dropped) {
  return hts_winprofile_argv_used(text, len, argc, NULL, dropped);
}
