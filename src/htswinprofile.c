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
#include <string.h>

/* WinHTTrack reads a line into 32000 bytes and keeps 31999 of them. */
#define WP_LINE_MAX 31999

/* The user-defined -N row of the Build list, past the 14 fixed structures. */
#define WP_BUILD_USERDEF 14

typedef TypedArray(char *) wp_words;

typedef struct {
  char *raw[WINPROFILE_KEY_COUNT]; /* first value of each key, still escaped */
  char *charset;
  hts_boolean *used;
  hts_boolean merged[WINPROFILE_KEY_COUNT]; /* sent with a composed box */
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

/* Push FLAG glued to KEY's value, as WinHTTrack's compact flags are. */
static void wp_glued(wp_ctx *c, const char *flag, const char *key) {
  String v = STRING_EMPTY, w = STRING_EMPTY;

  wp_text(c, key, &v);
  /* A space would hide a second option inside the one word. */
  if (StringLength(v) != 0 && strpbrk(StringBuff(v), " \t\r\n") == NULL) {
    StringCat(w, flag);
    StringCat(w, StringBuff(v));
    (void) !wp_opt(c, StringBuff(w));
  }
  StringFree(v);
  StringFree(w);
}

/* May V follow an option as its value? It must be shorter than CAP, not look
   like an option, and hold no control byte when CTRL is false. */
static hts_boolean wp_value_ok(const char *v, size_t cap, hts_boolean ctrl) {
  const size_t len = strlen(v);
  size_t i;

  if (len == 0 || len >= cap || v[0] == '-')
    return HTS_FALSE;
  for (i = 0; i < len && !ctrl; i++)
    if ((unsigned char) v[i] < ' ')
      return HTS_FALSE;
  return HTS_TRUE;
}

/* Push OPT then V, when V is a value the engine takes. */
static void wp_pair(wp_ctx *c, const char *opt, const char *v, size_t cap,
                    hts_boolean ctrl) {
  if (wp_value_ok(v, cap, ctrl) && wp_opt(c, opt))
    wp_word(c, v);
}

/* Push KEY's value after OPT. */
static void wp_keyed(wp_ctx *c, const char *opt, const char *key, size_t cap,
                     hts_boolean ctrl) {
  String v = STRING_EMPTY;

  wp_text(c, key, &v);
  wp_pair(c, opt, StringBuff(v) != NULL ? StringBuff(v) : "", cap, ctrl);
  StringFree(v);
}

/* Push OPT then V once "OPT=V" passes the command line's range check. */
static void wp_checked(wp_ctx *c, const char *opt, const char *v) {
  String w = STRING_EMPTY;

  StringCat(w, opt);
  StringCat(w, "=");
  StringCat(w, v);
  if (wp_value_ok(v, HTS_CDLMAXSIZE, HTS_FALSE) &&
      hts_check_option(StringBuff(w)) == HTS_LIVE_OK) {
    wp_word(c, opt);
    wp_word(c, v);
  }
  StringFree(w);
}

/* Split a "--opt=N" FLAG into "--opt=" and N; FALSE for any other shape. */
static hts_boolean wp_numeric_flag(const char *flag, hts_span *opt, int *n) {
  const char *const eq = strchr(flag, '=');
  const char *p;

  if (eq == NULL || eq[1] == '\0')
    return HTS_FALSE;
  for (p = eq + 1; *p != '\0'; p++)
    if (!hts_isdigit((unsigned char) *p))
      return HTS_FALSE;
  *opt = hts_span_between(flag, eq + 1);
  *n = wp_parse_int(eq + 1, 0);
  return HTS_TRUE;
}

/* Push the flag for KEY's box, and return whether the box is set. A set box
   whose composed boxes name the same "--opt=N" sends one flag for them all,
   their N added, since a second one would replace the first. */
static hts_boolean wp_box(wp_ctx *c, const char *key) {
  const hts_boolean set = wp_int(c, key) != 0;
  const int row = wp_find(hts_span_of(key));
  const char *flag;
  hts_span opt, peers, peer;
  int sum;

  if (row < 0 || c->merged[row])
    return set;
  flag = set ? winprofile_keys[row].flag_on : winprofile_keys[row].flag_off;
  if (flag[0] == '\0')
    return set;
  if (!set || !wp_numeric_flag(flag, &opt, &sum)) {
    (void) !wp_opt(c, flag);
    return set;
  }
  peers = hts_span_of(winprofile_keys[row].composed_with);
  while (hts_span_next_in(&peers, ',', &peer)) {
    const int p = wp_find(peer);
    hts_span popt;
    int n;

    if (p >= 0 && strcmp(winprofile_keys[p].kind, "checkbox") == 0 &&
        wp_numeric_flag(winprofile_keys[p].flag_on, &popt, &n) &&
        hts_span_eq(opt, popt)) {
      c->merged[p] = HTS_TRUE;
      if (wp_int(c, winprofile_keys[p].key) != 0 && n <= INT_MAX - sum)
        sum += n;
    }
  }
  {
    String w = STRING_EMPTY, num = STRING_EMPTY;

    StringCopySpan(&w, opt);
    StringSprintf(num, "%d", sum);
    StringCat(w, StringBuff(num));
    (void) !wp_opt(c, StringBuff(w));
    StringFree(w);
    StringFree(num);
  }
  return set;
}

/* Push KEY's box only when its GATE box is set, as WinHTTrack nests it. */
static void wp_gated_box(wp_ctx *c, const char *key, hts_boolean gate) {
  if (gate)
    (void) !wp_box(c, key);
  else
    (void) wp_int(c, key);
}

/* Push the INDEX-th of the N FLAGS, nothing when it has none or it is empty. */
static void wp_ladder(wp_ctx *c, int index, const char *const *flags, int n) {
  if (index >= 0 && index < n && flags[index][0] != '\0')
    (void) !wp_opt(c, flags[index]);
}

static hts_span wp_trim(const String *s) {
  return hts_span_trim(hts_span_at(StringBuff(*s), StringLength(*s)), " \t\r\n",
                       " \t\r\n");
}

static void wp_trimmed(const String *s, String *out) {
  const hts_span t = wp_trim(s);

  StringCopySpan(out, t);
}

static hts_boolean wp_digits(const String *s) {
  size_t i;

  for (i = 0; i < StringLength(*s); i++)
    if (!hts_isdigit((unsigned char) StringSub(*s, i)))
      return HTS_FALSE;
  return StringLength(*s) != 0;
}

/* The WARC group, the sitemap and single-file, each gated by its box. */
static void wp_gated(wp_ctx *c) {
  String v = STRING_EMPTY, t = STRING_EMPTY;
  const hts_boolean warc = wp_box(c, "Warc");

  wp_gated_box(c, "WarcCdx", warc);
  wp_gated_box(c, "Wacz", warc);

  wp_text(c, "SitemapUrl", &v);
  wp_trimmed(&v, &t);
  if (wp_int(c, "Sitemap") != 0) {
    if (wp_value_ok(StringBuff(t), HTS_URLMAXSIZE, HTS_TRUE))
      wp_pair(c, "--sitemap-url", StringBuff(t), HTS_URLMAXSIZE, HTS_TRUE);
    else
      (void) !wp_opt(c, "--sitemap");
  }

  wp_text(c, "SingleFileMaxSize", &v);
  wp_trimmed(&v, &t);
  if (wp_int(c, "SingleFile") != 0) {
    (void) !wp_opt(c, "--single-file");
    if (wp_digits(&t) && wp_parse_int(StringBuff(t), 0) > 0)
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

  if (!wp_value_ok(v, HTS_ACCEPT_MAXSIZE, HTS_FALSE))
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
    wp_pair(c, "-%X", StringBuff(line), HTS_CDLMAXSIZE, HTS_TRUE);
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
    wp_pair(c, "-P", StringBuff(w), HTS_CDLMAXSIZE, HTS_FALSE);
  }
  StringFree(host);
  StringFree(port);
  StringFree(w);
}

/* hts_scan_token() over KEY's value: each --host-alias rule, glued across a
   ',' or '=' as splitRulesInArray() does, or each filter rule. */
static void wp_tokens(wp_ctx *c, const char *key, hts_boolean alias) {
  String v = STRING_EMPTY, rule = STRING_EMPTY;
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
    } else if (StringLength(rule) < HTS_CDLMAXSIZE &&
               hts_check_option(StringBuff(rule)) == HTS_LIVE_OK) {
      /* WinHTTrack passes the options and URLs typed here through too. */
      wp_word(c, StringBuff(rule));
    }
  }
  freet(scratch);
  StringFree(v);
  StringFree(rule);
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
    wp_pair(c, "--assume", StringBuff(key), HTS_CDLMAXSIZE, HTS_FALSE);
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
  String v = STRING_EMPTY, w = STRING_EMPTY;
  int dos, buildno, primary, other;
  hts_boolean htmlfirst;

  wp_glued(c, "-r", "Depth");
  wp_glued(c, "-%e", "ExtDepth");
  (void) !wp_box(c, "Cache");
  (void) !wp_box(c, "NoRecatch");
  (void) !wp_box(c, "Test");
  (void) !wp_box(c, "ParseAll");
  (void) !wp_box(c, "Near");
  (void) !wp_box(c, "NoExternalPages");
  (void) !wp_box(c, "NoPurgeOldFiles");
  (void) !wp_box(c, "NoPwdInPages");
  (void) !wp_box(c, "NoQueryStrings");
  wp_ladder(c, wp_int(c, "FollowRobotsTxt"), robots, 3);
  (void) !wp_box(c, "Cookies");
  wp_ladder(c, wp_int(c, "CheckType"), checktype, 3);
  (void) !wp_box(c, "ParseJava");
  (void) !wp_box(c, "StoreAllInCache");
  wp_ladder(c, wp_int(c, "LogType"), logtype, 3);
  (void) !wp_box(c, "DebugMode");
  (void) !wp_box(c, "HTTP10");
  (void) !wp_box(c, "TolerantRequests");
  (void) !wp_box(c, "UpdateHack");
  (void) !wp_box(c, "URLHack");

  buildno = wp_int(c, "Build");
  wp_text(c, "BuildString", &v);
  wp_ladder(c, buildno, build, WP_BUILD_USERDEF);
  if (buildno == WP_BUILD_USERDEF)
    wp_pair(c, "-N", StringBuff(v), HTS_USERDEF_MAXSIZE, HTS_TRUE);

  dos = wp_int(c, "Dos");
  if ((dos & 1) != 0)
    (void) !wp_opt(c, "-L0");
  else if ((dos & 2) != 0)
    (void) !wp_opt(c, "-L2");
  (void) !wp_box(c, "Index");
  (void) !wp_box(c, "WordIndex");
  (void) !wp_box(c, "MailIndex");
  htmlfirst = wp_box(c, "HTMLFirst");
  primary = wp_int(c, "PrimaryScan");
  if (!(primary == 3 && htmlfirst))
    wp_ladder(c, primary, scan, 5);
  wp_ladder(c, wp_int(c, "Travel"), travel, 4);
  wp_ladder(c, wp_int(c, "GlobalTravel"), travel2, 4);
  wp_ladder(c, wp_int(c, "RewriteLinks"), links, 4);

  wp_glued(c, "-M", "MaxAll");
  wp_glued(c, "-G", "MaxWait");
  wp_text(c, "MaxOther", &v);
  other = StringLength(v) != 0;
  StringCat(w, "-m");
  StringCat(w, other ? StringBuff(v) : "0");
  wp_text(c, "MaxHtml", &v);
  StringCat(w, ",");
  StringCat(w, StringLength(v) != 0 ? StringBuff(v) : "0");
  if (other || StringLength(v) != 0)
    (void) !wp_opt(c, StringBuff(w));
  wp_glued(c, "-c", "Sockets");
  wp_glued(c, "-T", "TimeOut");
  wp_glued(c, "-J", "RateOut");
  wp_glued(c, "-R", "Retry");
  (void) !wp_box(c, "RemoveTimeout");
  (void) !wp_box(c, "RemoveRateout");
  (void) !wp_box(c, "KeepAlive");
  (void) !wp_box(c, "Log");
  (void) !wp_box(c, "NoErrorPages");
  wp_glued(c, "-E", "MaxTime");
  wp_glued(c, "-A", "MaxRate");
  wp_glued(c, "-%c", "MaxConn");
  wp_glued(c, "-#L", "MaxLinks");
  (void) !wp_box(c, "UseHTTPProxyForFTP");
  StringFree(v);
  StringFree(w);
}

/* The words lance() adds after the compacted one. */
static void wp_args(wp_ctx *c) {
  String v = STRING_EMPTY, t = STRING_EMPTY;

  wp_gated(c);
  (void) !wp_box(c, "Changes");
  wp_keyed(c, "-F", "UserID", HTS_CDLMAXSIZE, HTS_FALSE);
  wp_keyed(c, "-%F", "Footer", HTS_FOOTER_MAXSIZE, HTS_TRUE);
  wp_keyed(c, "-%l", "AcceptLanguage", HTS_LANGISO_MAXSIZE, HTS_TRUE);
  wp_keyed(c, "-%R", "DefaultReferer", HTS_REFERER_MAXSIZE, HTS_TRUE);
  wp_accept(c);
  wp_headers(c);
  wp_proxy(c);
  wp_keyed(c, "--cookies-file", "CookiesFile", HTS_CDLMAXSIZE, HTS_TRUE);
  wp_text(c, "PauseFiles", &v);
  if (StringLength(v) != 0)
    wp_checked(c, "--pause", StringBuff(v));
  wp_text(c, "MaxRetryAfter", &v);
  wp_trimmed(&v, &t);
  if (wp_digits(&t) &&
      wp_parse_int(StringBuff(t), 0) <= HTS_MAX_RETRY_AFTER_LIMIT)
    wp_checked(c, "--max-retry-after", StringBuff(t));
  (void) !wp_box(c, "KeepWww");
  (void) !wp_box(c, "KeepSlashes");
  (void) !wp_box(c, "KeepQueryOrder");
  wp_keyed(c, "--strip-query", "StripQuery", HTS_CDLMAXSIZE, HTS_TRUE);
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
      (argv = (char **) malloct((n + 1) * sizeof(char *))) != NULL) {
    for (i = 0; i < n; i++)
      argv[i] = TypedArrayNth(c.words, i);
    argv[n] = NULL;
    if (argc != NULL)
      *argc = (int) n;
  } else {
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
