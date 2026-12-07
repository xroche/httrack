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
   winprofile-keys.tsv. */

#include "htswinprofile.h"

#include "htsarrays.h"
#include "htsbuf.h"
#include "htsctype.h"
#include "htssafe.h"
#include "htsstrings.h"
#include "htsurlport.h"
#include "winprofile-keys.h"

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
  row = wp_find(key);
  if (row >= 0 && c->raw[row] == NULL)
    c->raw[row] = wp_dup(c, value);
}

/* Split the text as linput() would: CR, TAB and FF dropped, a NUL ending the
   line, and the bytes past WP_LINE_MAX lost. An empty line ends the file. */
static void wp_read_lines(wp_ctx *c, hts_span rest) {
  String line = STRING_EMPTY;

  while (rest.len != 0) {
    const hts_span raw = hts_span_take_until(&rest, "\n");
    size_t i;

    rest = hts_span_skip(rest, 1);
    StringClear(line);
    for (i = 0; i < raw.len && raw.p[i] != '\0'; i++) {
      const char ch = raw.p[i];

      if (ch != '\r' && ch != '\t' && ch != '\f' &&
          StringLength(line) < WP_LINE_MAX)
        StringAddchar(line, ch);
    }
    if (StringLength(line) == 0)
      break;
    wp_store(c, hts_span_at(StringBuff(line), StringLength(line)));
  }
  StringFree(line);
}

/* sscanf("%d") without its overflow: DFLT when S starts with no number. */
static int wp_parse_int(const char *s, int dflt) {
  int sign = 1;
  long n = 0;

  while (hts_isspace((unsigned char) *s))
    s++;
  if (*s == '-' || *s == '+')
    sign = *s++ == '-' ? -1 : 1;
  if (!hts_isdigit((unsigned char) *s))
    return dflt;
  for (; hts_isdigit((unsigned char) *s); s++)
    if (n <= INT_MAX)
      n = n * 10 + (*s - '0');
  if (n > INT_MAX)
    n = INT_MAX;
  return (int) (sign * n);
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

static void wp_word(wp_ctx *c, const char *w) {
  char *copy = wp_dup(c, hts_span_of(w));

  if (copy != NULL && !TypedArrayPush(c->words, copy)) {
    freet(copy);
    c->failed = HTS_TRUE;
  }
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

/* Push FLAG glued to KEY's value, as WinHTTrack's compact flags are. */
static void wp_glued(wp_ctx *c, const char *flag, const char *key) {
  String v = STRING_EMPTY, w = STRING_EMPTY;

  wp_text(c, key, &v);
  /* A space would hide a second option inside the one word. */
  if (StringLength(v) != 0 && wp_printable(StringBuff(v), HTS_FALSE)) {
    StringCat(w, flag);
    StringCat(w, StringBuff(v));
    wp_flag(c, StringBuff(w));
  }
  StringFree(v);
  StringFree(w);
}

/* May V follow an option as its value? It must be shorter than CAP, not look
   like an option, and hold no control byte, which would split a header. */
static hts_boolean wp_value_ok(const char *v, size_t cap) {
  return v != NULL && v[0] != '\0' && v[0] != '-' && strlen(v) < cap &&
         wp_printable(v, HTS_TRUE);
}

/* Push OPT then V, when V is a value the engine takes. */
static void wp_pair(wp_ctx *c, const char *opt, const char *v, size_t cap) {
  if (wp_value_ok(v, cap) && wp_opt(c, opt))
    wp_word(c, v);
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
  String w = STRING_EMPTY;

  StringCat(w, opt);
  StringCat(w, "=");
  StringCat(w, v);
  if (wp_value_ok(v, HTS_CDLMAXSIZE) &&
      hts_check_option(StringBuff(w)) == HTS_LIVE_OK) {
    wp_word(c, opt);
    wp_word(c, v);
  }
  StringFree(w);
}

/* Is KEY's box ticked? */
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

/* S with its outer blanks cut, into OUT. */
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

/* The WARC group, the sitemap and single-file, each gated by its box. */
static void wp_gated(wp_ctx *c) {
  String v = STRING_EMPTY, t = STRING_EMPTY;

  wp_box(c, "Warc");
  /* WarcCdx is read even when Warc is off, so the table check counts it. */
  if (wp_set(c, "WarcCdx") && wp_set(c, "Warc"))
    wp_box(c, "WarcCdx");
  wp_box(c, "Wacz");

  wp_text(c, "SitemapUrl", &v);
  wp_trimmed(&v, &t);
  if (wp_set(c, "Sitemap")) {
    if (wp_value_ok(StringBuff(t), HTS_URLMAXSIZE))
      wp_pair(c, "--sitemap-url", StringBuff(t), HTS_URLMAXSIZE);
    else
      wp_flag(c, "--sitemap");
  }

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

/* Is V an Accept value for its own row? The default row also refuses one
   starting with a kind and '=', which the engine would file under that kind. */
static hts_boolean wp_accept_ok(const char *v, hts_boolean dflt) {
  const char *const *kinds = hts_accept_kinds();
  const char *const eq = strchr(v, '=');
  int k;

  if (!wp_value_ok(v, HTS_ACCEPT_MAXSIZE))
    return HTS_FALSE;
  for (k = 0; dflt && eq != NULL && kinds[k] != NULL; k++)
    if (hts_span_eq(hts_span_between(v, eq), hts_span_of(kinds[k])))
      return HTS_FALSE;
  return HTS_TRUE;
}

static void wp_accept(wp_ctx *c) {
  const char *const *kinds = hts_accept_kinds();
  String key = STRING_EMPTY, v = STRING_EMPTY, w = STRING_EMPTY;
  int k;

  wp_text(c, "AcceptDefault", &v);
  if (wp_accept_ok(StringBuff(v), HTS_TRUE) && wp_opt(c, "--accept"))
    wp_word(c, StringBuff(v));
  for (k = 0; kinds[k] != NULL; k++) {
    StringClear(key);
    StringCat(key, "Accept");
    StringAddchar(key, (char) hts_toupper((unsigned char) kinds[k][0]));
    StringCat(key, kinds[k] + 1);
    wp_text(c, StringBuff(key), &v);
    if (wp_accept_ok(StringBuff(v), HTS_FALSE) && wp_opt(c, "--accept")) {
      StringClear(w);
      StringCat(w, kinds[k]);
      StringCat(w, "=");
      StringCat(w, StringBuff(v));
      wp_word(c, StringBuff(w));
    }
  }
  StringFree(key);
  StringFree(v);
  StringFree(w);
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

  wp_text(c, "Proxy", &host);
  wp_text(c, "Port", &port);
  if (StringLength(host) != 0) {
    StringCat(w, type >= 0 && type < 3 ? schemes[type] : "");
    StringCat(w, StringBuff(host));
    StringCat(w, ":");
    StringCat(w, StringBuff(port) != NULL ? StringBuff(port) : "");
    /* a host and a port hold no space */
    if (wp_printable(StringBuff(w), HTS_FALSE))
      wp_pair(c, "-P", StringBuff(w), HTS_CDLMAXSIZE);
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
    if (alias) {
      if (StringLength(rule) < HTS_URLMAXSIZE &&
          hts_host_alias_rule_ok(StringBuff(rule)) && wp_opt(c, "--host-alias"))
        wp_word(c, StringBuff(rule));
    } else {
      /* the value of a dropped option goes with it */
      const hts_boolean value =
          StringLength(option) != 0 &&
          wp_takes_value(StringBuffRW(option), StringBuffRW(rule));

      StringClear(option);
      if (value)
        continue;
      /* Unlike WinHTTrack, which passes an option typed here through. */
      if (wp_is_option(StringBuff(rule)))
        StringCopy(option, StringBuff(rule));
      else if (StringLength(rule) < HTS_CDLMAXSIZE &&
               hts_check_option(StringBuff(rule)) == HTS_LIVE_OK)
        wp_word(c, StringBuff(rule));
    }
  }
  freet(scratch);
  StringFree(v);
  StringFree(rule);
  StringFree(option);
}

static void wp_mime(wp_ctx *c) {
  String key = STRING_EMPTY, ext = STRING_EMPTY, mime = STRING_EMPTY,
         w = STRING_EMPTY;
  int i;

  for (i = 1; i <= 8; i++) {
    StringClear(key);
    StringSprintf(key, "MIMEDefsExt%d", i);
    wp_text(c, StringBuff(key), &ext);
    StringClear(key);
    StringSprintf(key, "MIMEDefsMime%d", i);
    wp_text(c, StringBuff(key), &mime);
    if (StringLength(ext) + StringLength(mime) == 0)
      continue;
    StringClear(w);
    StringCat(w, StringBuff(ext) != NULL ? StringBuff(ext) : "");
    StringCat(w, "=");
    StringCat(w, StringBuff(mime) != NULL ? StringBuff(mime) : "");
    wp_trimmed(&w, &key);
    wp_pair(c, "--assume", StringBuff(key), HTS_CDLMAXSIZE);
  }
  StringFree(key);
  StringFree(ext);
  StringFree(mime);
  StringFree(w);
}

/* WinHTTrack's compacted first word, one flag per word here. */
static void wp_compact(wp_ctx *c) {
  static const char *const robots[] = {"-s0", "-s1", "-s2"};
  static const char *const checktype[] = {"-u0", "-u1", "-u2"};
  static const char *const logtype[] = {"", "-z", "-Z"};
  static const char *const build[] = {
      "-N0",   "-N1",   "-N2",   "-N3",   "-N4",   "-N5",  "-N100",
      "-N101", "-N102", "-N103", "-N104", "-N105", "-N99", "-N199"};
  static const char *const scan[] = {"-p0", "-p1", "-p2", "-p3", "-p7"};
  static const char *const travel[] = {"-S", "-D", "-U", "-B"};
  static const char *const travel2[] = {"-a", "-d", "-l", "-e"};
  static const char *const links[] = {"-K0", "-K", "-K3", "-K4"};
  String v = STRING_EMPTY, h = STRING_EMPTY, w = STRING_EMPTY;
  int dos, buildno, primary, host;

  wp_glued(c, "-r", "Depth");
  wp_glued(c, "-%e", "ExtDepth");
  wp_box(c, "Cache");
  wp_box(c, "NoRecatch");
  wp_box(c, "Test");
  wp_box(c, "ParseAll");
  wp_box(c, "Near");
  wp_box(c, "NoExternalPages");
  wp_box(c, "NoPurgeOldFiles");
  wp_box(c, "NoPwdInPages");
  wp_box(c, "NoQueryStrings");
  wp_ladder(c, wp_int(c, "FollowRobotsTxt"), robots, 3);
  wp_box(c, "Cookies");
  wp_ladder(c, wp_int(c, "CheckType"), checktype, 3);
  wp_box(c, "ParseJava");
  wp_box(c, "StoreAllInCache");
  wp_ladder(c, wp_int(c, "LogType"), logtype, 3);
  wp_box(c, "DebugMode");
  wp_box(c, "HTTP10");
  wp_box(c, "TolerantRequests");
  wp_box(c, "UpdateHack");
  wp_box(c, "URLHack");

  buildno = wp_int(c, "Build");
  wp_text(c, "BuildString", &v);
  wp_ladder(c, buildno, build, WP_BUILD_USERDEF);
  if (buildno == WP_BUILD_USERDEF)
    wp_pair(c, "-N", StringBuff(v), HTS_USERDEF_MAXSIZE);

  dos = wp_int(c, "Dos");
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
    wp_ladder(c, primary, scan, 5);
  wp_ladder(c, wp_int(c, "Travel"), travel, 4);
  wp_ladder(c, wp_int(c, "GlobalTravel"), travel2, 4);
  wp_ladder(c, wp_int(c, "RewriteLinks"), links, 4);

  wp_glued(c, "-M", "MaxAll");
  wp_glued(c, "-G", "MaxWait");
  wp_text(c, "MaxOther", &v);
  wp_text(c, "MaxHtml", &h);
  if (StringLength(v) != 0 || StringLength(h) != 0) {
    StringCat(w, "-m");
    StringCat(w, StringLength(v) != 0 ? StringBuff(v) : "0");
    StringCat(w, ",");
    StringCat(w, StringLength(h) != 0 ? StringBuff(h) : "0");
    if (wp_printable(StringBuff(w), HTS_FALSE))
      wp_flag(c, StringBuff(w));
  }
  wp_glued(c, "-c", "Sockets");
  wp_glued(c, "-T", "TimeOut");
  wp_glued(c, "-J", "RateOut");
  wp_glued(c, "-R", "Retry");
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
  wp_glued(c, "-E", "MaxTime");
  wp_glued(c, "-A", "MaxRate");
  wp_glued(c, "-%c", "MaxConn");
  wp_glued(c, "-#L", "MaxLinks");
  wp_box(c, "UseHTTPProxyForFTP");
  StringFree(v);
  StringFree(h);
  StringFree(w);
}

/* The words lance() adds after the compacted one. */
static void wp_args(wp_ctx *c) {
  String v = STRING_EMPTY, t = STRING_EMPTY;

  wp_gated(c);
  wp_box(c, "Changes");
  wp_keyed(c, "-F", "UserID", HTS_CDLMAXSIZE);
  wp_keyed(c, "-%F", "Footer", HTS_FOOTER_MAXSIZE);
  wp_keyed(c, "-%l", "AcceptLanguage", HTS_LANGISO_MAXSIZE);
  wp_keyed(c, "-%R", "DefaultReferer", HTS_REFERER_MAXSIZE);
  wp_accept(c);
  wp_headers(c);
  wp_proxy(c);
  /* The engine rewrites this file, so the caller passes a copy of it. */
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

HTSEXT_API void hts_winprofile_argv_free(char **argv) {
  size_t i;

  if (argv == NULL)
    return;
  for (i = 0; argv[i] != NULL; i++)
    freet(argv[i]);
  freet(argv);
}

char **hts_winprofile_argv_used(const char *text, size_t len, int *argc,
                                hts_boolean *used) {
  wp_ctx c;
  char **argv = NULL;
  size_t i, n;

  if (text == NULL)
    return NULL;
  memset(&c, 0, sizeof(c));
  c.used = used;
  wp_read_lines(&c, hts_span_at(text, len));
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
    if (hts_check_argv((int) n + 1, argv, NULL) == HTS_LIVE_OK) {
      memmove(argv, argv + 1, (n + 1) * sizeof(char *));
      if (argc != NULL)
        *argc = (int) n;
    } else {
      freet(argv);
    }
  }
  if (argv == NULL) {
    for (i = 0; i < n; i++)
      freet(TypedArrayNth(c.words, i));
  }
  TypedArrayFree(c.words);
  for (i = 0; i < WINPROFILE_KEY_COUNT; i++)
    freet(c.raw[i]);
  freet(c.charset);
  return argv;
}

HTSEXT_API char **hts_winprofile_argv(const char *text, size_t len, int *argc) {
  return hts_winprofile_argv_used(text, len, argc, NULL);
}
