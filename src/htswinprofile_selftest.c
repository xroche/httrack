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
/* File: htswinprofile_selftest.c subroutines:                  */
/*       self-tests for hts_winprofile_argv()                   */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"
#include "htsbundle.h"
#include "htswinprofile.h"
#include "winprofile-keys.h"

/* Print ARGV and EXPECT side by side and return 1 when they differ. */
static int wp_expect(const char *name, char **argv, const char *const *expect) {
  size_t i;

  for (i = 0; argv != NULL && argv[i] != NULL && expect[i] != NULL; i++)
    if (strcmp(argv[i], expect[i]) != 0)
      break;
  if (argv != NULL && argv[i] == NULL && expect[i] == NULL)
    return 0;
  fprintf(stderr, "%s: word %u is [%s], expected [%s]\n", name, (unsigned) i,
          argv == NULL      ? "(NULL argv)"
          : argv[i] != NULL ? argv[i]
                            : "(end)",
          expect[i] != NULL ? expect[i] : "(end)");
  return 1;
}

/* Does ARGV hold the N words of SEQ in a row? */
static hts_boolean wp_holds(char **argv, const char *const *seq, size_t n) {
  size_t i, k;

  for (i = 0; argv[i] != NULL; i++) {
    for (k = 0; k < n && argv[i + k] != NULL; k++)
      if (strcmp(argv[i + k], seq[k]) != 0)
        break;
    if (k == n)
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Does the engine's split of the start URL W read the host cookie_url_host()
   reads? W is cut at its bundle marker as hts_bundle_take() cuts it. */
static hts_boolean wp_engine_host_agrees(const char *w) {
  char url[HTS_CDLMAXSIZE], typed[HTS_CDLMAXSIZE * 3], host[HTS_URLMAXSIZE];
  const char *const at = strstrcase(w, HTS_BUNDLE_SUFFIX);
  lien_adrfil af;
  hts_span h;

  if (at == NULL || !hts_buf_put_span(HTS_BUF(url), hts_span_between(w, at)) ||
      !cookie_url_host(url, HTS_BUF(host)))
    return HTS_FALSE;
  /* a start URL with no scheme gets "http://", as seed_append() gives it */
  if (strstr(url, "://") == NULL) {
    if (!hts_buf_try_cpy(HTS_BUF(typed), "http://") ||
        !hts_buf_try_cat(HTS_BUF(typed), url))
      return HTS_FALSE;
    strcpybuff(url, typed);
  }
#if !HTS_USEOPENSSL
  /* this build cannot crawl https, so it has no split to compare */
  if (hts_starts_with_ci(url, "https:"))
    return HTS_TRUE;
#endif
  if (!hts_escape_typed_login(url, HTS_BUF(typed)) ||
      ident_url_absolute(typed, &af) < 0)
    return HTS_FALSE;
  h = hts_span_of(jump_identification_const(af.adr));
  h = hts_span_at(h.p, hts_span_find_any(h, ":"));
  return hts_span_eq_ci(h, hts_span_of(host));
}

static hts_boolean wp_has(char **argv, const char *word) {
  return wp_holds(argv, &word, 1);
}

/* Is WHO a whole entry of the comma-separated OWNERS? */
static hts_boolean wp_owned_by(const char *owners, const char *who) {
  hts_span rest = hts_span_of(owners), one;

  while (hts_span_next_in(&rest, ',', &one))
    if (hts_span_eq(one, hts_span_of(who)))
      return HTS_TRUE;
  return HTS_FALSE;
}

/* Every WinHTTrack setting with a value other than its default. */
static const char wp_full[] =
    "Near=1\r\nTest=1\r\nParseAll=0\r\nHTMLFirst=1\r\nKeepWww=1\r\n"
    "KeepSlashes=1\r\nKeepQueryOrder=1\r\nCache=0\r\nNoRecatch=1\r\n"
    "Index=0\r\nWordIndex=1\r\nMailIndex=1\r\nLog=0\r\nDebugMode=1\r\n"
    "RemoveTimeout=1\r\nRemoveRateout=1\r\nKeepAlive=0\r\n"
    "FollowRobotsTxt=0\r\nNoErrorPages=1\r\nNoExternalPages=1\r\n"
    "NoPwdInPages=1\r\nNoQueryStrings=1\r\nNoPurgeOldFiles=1\r\nWarc=1\r\n"
    "WarcCdx=1\r\nWacz=1\r\nSitemap=1\r\nSitemapUrl= http://e/sitemap.xml\r\n"
    "HostAlias=www.example.com , example.net = example.com\r\n"
    "SingleFile=1\r\nSingleFileMaxSize= 1000 \r\nChanges=1\r\nCookies=0\r\n"
    "CheckType=2\r\nParseJava=0\r\nHTTP10=1\r\nTolerantRequests=1\r\n"
    "UpdateHack=0\r\nURLHack=0\r\nCookiesFile=/tmp/c.txt\r\n"
    "PauseFiles=1:3\r\nMaxRetryAfter=120\r\nStoreAllInCache=1\r\n"
    "LogType=2\r\nUseHTTPProxyForFTP=0\r\nBuild=14\r\n"
    "BuildString=%%h/%%n.%%t\r\nPrimaryScan=4\r\nTravel=3\r\nGlobalTravel=2\r\n"
    "RewriteLinks=3\r\nStripQuery=utm_*\r\nMaxHtml=200\r\nMaxOther=100\r\n"
    "MaxAll=5000\r\nMaxWait=4000\r\nSockets=6\r\nRetry=3\r\nMaxTime=600\r\n"
    "TimeOut=30\r\nRateOut=100\r\nFooter=<!-- x {url} -->\r\n"
    "OtherHeaders=X-A: 1%0d%0aX-B: 2\r\nDefaultReferer=http://r.example/\r\n"
    "AcceptDefault=text/*;q=0.5\r\nAcceptDocument=a/1\r\nAcceptIframe=a/2\r\n"
    "AcceptFrame=a/3\r\nAcceptImage=a/4\r\nAcceptStyle=a/5\r\n"
    "AcceptScript=a/6\r\nAcceptFont=a/7\r\nAcceptAudio=a/8\r\n"
    "AcceptVideo=a/9\r\nAcceptObject=a/10\r\nAcceptEmbed=a/11\r\n"
    "MaxRate=25000\r\nWildCardFilters=+*.png -*.gif\r\n"
    "Proxy=proxy.example\r\nPort=3128\r\nProxyType=1\r\nDepth=4\r\n"
    "ExtDepth=1\r\nMaxConn=5\r\nMaxLinks=100000\r\nMIMEDefsExt1=php\r\n"
    "MIMEDefsMime1=text/html\r\nDos=3\r\nUserID=TestAgent/1.0\r\n"
    "AcceptLanguage=fr, en\r\nCategory=Stuff\r\nCharset=UTF-8\r\n"
    "ProfileFormat=1\r\nCurrentUrl=http://x/\r\nCurrentAction=2\r\n"
    "WarcFile=x.warc\r\nWarcMaxSize=100\r\nDebugging=1\r\nProjectName=p\r\n"
    "KeepDoubleSlashes=1\r\nCleanUrls=1\r\nKeepExtension=1\r\nManifest=1\r\n"
    "Events=1\r\nTypeCheck=2\r\n";

/* What lance() builds from wp_full, one compacted flag per word, with the
   --warc-file WinHTTrack never sends. */
static const char *const wp_full_argv[] = {
    "-r4",
    "-%e1",
    "--cache=0",
    "--do-not-recatch",
    "--test",
    "--extended-parsing=0",
    "--near",
    "--replace-external",
    "--purge-old=0",
    "--disable-passwords",
    "--include-query-string=0",
    "-s0",
    "--cookies=0",
    "-u2",
    "--parse-java=0",
    "--store-all-in-cache",
    "-Z",
    "--debug-headers",
    "--http-10",
    "--tolerant",
    "--urlhack=0",
    "-N",
    "%h/%n.%t",
    "-L0",
    "--index=0",
    "--search-index",
    "--mime-html",
    "--priority=7",
    "-p7",
    "-B",
    "-l",
    "-K4",
    "-M5000",
    "-G4000",
    "-m100,200",
    "-c6",
    "-T30",
    "-J100",
    "-R3",
    "--host-control=3",
    "--keep-alive=0",
    "--do-not-log",
    "--generate-errors=0",
    "-E600",
    "-A25000",
    "-%c5",
    "-#L100000",
    "--httpproxy-ftp=0",
    "--warc",
    "--warc-file",
    "x.warc",
    "--warc-cdx",
    "--wacz",
    "--warc-max-size",
    "100",
    "--sitemap-url",
    "http://e/sitemap.xml",
    "--single-file",
    "--single-file-max-size",
    "1000",
    "--changes",
    "--clean-urls",
    "-%t",
    "--manifest",
    "--events",
    "-%D0",
    "-F",
    "TestAgent/1.0",
    "-%F",
    "<!-- x {url} -->",
    "-%l",
    "fr, en",
    "-%R",
    "http://r.example/",
    "--accept",
    "text/*;q=0.5",
    "--accept",
    "document=a/1",
    "--accept",
    "iframe=a/2",
    "--accept",
    "frame=a/3",
    "--accept",
    "image=a/4",
    "--accept",
    "style=a/5",
    "--accept",
    "script=a/6",
    "--accept",
    "font=a/7",
    "--accept",
    "audio=a/8",
    "--accept",
    "video=a/9",
    "--accept",
    "object=a/10",
    "--accept",
    "embed=a/11",
    "-%X",
    "X-A: 1",
    "-%X",
    "X-B: 2",
    "-P",
    "socks5://proxy.example:3128",
    "--pause",
    "1:3",
    "--max-retry-after",
    "120",
    "--keep-www-prefix",
    "--keep-double-slashes",
    "--keep-query-order",
    "--strip-query",
    "utm_*",
    "--host-alias",
    "www.example.com,example.net=example.com",
    "+*.png",
    "-*.gif",
    "--assume",
    "php=text/html",
    NULL};

/* What an empty profile gives: WinHTTrack's defaults. */
static const char *const wp_empty_argv[] = {
    "--cache=2",
    "--extended-parsing",
    "-s2",
    "-u1",
    "--updatehack",
    "--urlhack",
    "-N0",
    "--search-index=0",
    "-p3",
    "-D",
    "-a",
    "-K0",
    "--keep-alive",
    "--single-log",
    "--httpproxy-ftp",
    "-%F",
    "<!-- Mirrored from {url} by HTTrack Website Copier/3.x [XR&CO], {date} "
    "-->",
    "+*.png",
    "+*.gif",
    "+*.jpg",
    "+*.jpeg",
    "+*.webp",
    "+*.avif",
    "+*.svg",
    "+*.css",
    "+*.js",
    "+*.woff2",
    "+*.woff",
    "+*.ttf",
    "+*.otf",
    "+*.mp4",
    "+*.webm",
    "-ad.doubleclick.net/*",
    "-mime:application/foobar",
    NULL};

/* A profile, the words it adds to the empty profile's argv, and any word it
   must not add. */
static const struct {
  const char *profile;
  const char *words[3];
  const char *absent;
} wp_qt_cases[] = {
    {"BrowserHeaders=0", {"--browser-headers=0"}, NULL},
    {"Utf8Conversion=0", {"--utf8-conversion=0"}, NULL},
    {"NoCompression=1", {"--disable-compression"}, NULL},
    {"FromEmail= me@example.com ", {"--from", "me@example.com"}, NULL},
    /* (none) is the engine's empty value */
    {"FromEmail=(none)", {"--from", ""}, NULL},
    {"BindAddress= 192.0.2.1 ", {"--bind", "192.0.2.1"}, NULL},
    {"IPVersion=1", {"--protocol=4"}, NULL},
    {"IPVersion=2", {"--protocol=6"}, NULL},
    {"Mptcp=1", {"--mptcp"}, NULL},
    {"Mptcp=2", {"--mptcp=0"}, NULL},
    {"Sandbox=1\r\nSandboxRead= /mnt/lib ",
     {"--sandbox", "--sandbox-read", "/mnt/lib"},
     NULL},
    /* a profile cannot turn the sandbox off */
    {"Sandbox=2\r\nSandboxRead=/mnt/lib", {NULL}, "--sandbox-read"},
    {"Sandbox=2", {NULL}, "--sandbox=0"},
    {"Mptcp=3", {NULL}, "--mptcp"},
    /* hostile values are dropped with their option */
    {"FromEmail=--sandbox=0", {NULL}, "--from"},
    {"BindAddress=-#L1", {NULL}, "--bind"},
    {"FromEmail=a@b%0d%0aX: y", {NULL}, "--from"},
    {"Sandbox=1\r\nSandboxRead=/a%0a/etc", {"--sandbox"}, "--sandbox-read"},
    /* each default sends nothing */
    {"CheckCert=0\r\nBrowserHeaders=1\r\nUtf8Conversion=1\r\n"
     "NoCompression=0\r\nIPVersion=0\r\nMptcp=0\r\nSandbox=0\r\n"
     "SandboxRead=/mnt/lib",
     {NULL},
     "--sandbox-read"},
    {"CheckCert=1", {"--check-cert"}, NULL},
    {"CleanUrls=1", {"--clean-urls"}, NULL},
    {"CleanUrls=0", {NULL}, "--clean-urls"},
    {"KeepExtension=1", {"-%t"}, NULL},
    {"KeepExtension=0", {NULL}, "-%t"},
    {"Manifest=1", {"--manifest"}, NULL},
    {"Manifest=0", {NULL}, "--manifest"},
    {"Events=1", {"--events"}, NULL},
    {"Events=0", {NULL}, "--events"},
    {"TypeCheck=0", {"-%N0"}, NULL},
    /* each TypeCheck=1 row rules out one of -%N0 and -%D0 */
    {"TypeCheck=1", {NULL}, "-%N0"},
    {"TypeCheck=1", {NULL}, "-%D0"},
    {"TypeCheck=2", {"-%D0"}, NULL},
    /* out of range reads as the default */
    {"TypeCheck=3", {NULL}, "-%D0"},
    {"TypeCheck=-1", {NULL}, "-%N0"},
    {"TypeCheck=x", {NULL}, "-%N0"},
    {"Warc=1\r\nWarcMaxSize= 5000 ",
     {"--warc", "--warc-max-size", "5000"},
     NULL},
    {"Warc=0\r\nWarcMaxSize=5000", {NULL}, "--warc-max-size"},
    {"WarcMaxSize=5000", {NULL}, "--warc-max-size"},
    {"Warc=1\r\nWarcMaxSize=0", {"--warc"}, "--warc-max-size"},
    {"Warc=1\r\nWarcMaxSize=", {"--warc"}, "--warc-max-size"},
    {"Warc=1\r\nWarcMaxSize=big", {"--warc"}, "--warc-max-size"},
    {"Warc=1\r\nWarcMaxSize=10M", {"--warc"}, "--warc-max-size"},
    {"Warc=1\r\nWarcMaxSize=-5", {"--warc"}, "--warc-max-size"},
    {"Warc=1\r\nWarcMaxSize=5000000000",
     {"--warc", "--warc-max-size", "5000000000"},
     NULL},
    {"Warc=1\r\nWarcMaxSize=1", {"--warc", "--warc-max-size", "1"}, NULL},
    {"Warc=1\r\nWarcMaxSize=9223372036854775808",
     {"--warc"},
     "--warc-max-size"},
    {"WarcCdx=1\r\nWarcMaxSize=5000", {NULL}, "--warc-max-size"},
};

/* Does each row's key add its words to the empty profile's argv, and nothing
   else? */
static int wp_qt_keys(void) {
  const size_t base = sizeof(wp_empty_argv) / sizeof(char *) - 1;
  size_t i;
  int fail = 0;

  for (i = 0; i < sizeof(wp_qt_cases) / sizeof(wp_qt_cases[0]); i++) {
    const char *const prof = wp_qt_cases[i].profile;
    const char *const *want = wp_qt_cases[i].words;
    size_t n = 0;
    int argc = -1;
    char **words = hts_winprofile_argv(prof, strlen(prof), &argc);

    while (n < 3 && want[n] != NULL)
      n++;
    if (words == NULL || argc != (int) (base + n) ||
        (n != 0 && !wp_holds(words, want, n)) ||
        (wp_qt_cases[i].absent != NULL &&
         wp_has(words, wp_qt_cases[i].absent))) {
      fprintf(stderr, "qt key: [%s] gave %d words, want %u more than empty\n",
              prof, argc, (unsigned) n);
      fail = 1;
    }
    hts_winprofile_argv_free(words);
  }
  /* a value past the engine's cap is dropped with its option */
  {
    String prof = STRING_EMPTY;
    char **words;
    int argc = -1;

    StringCat(prof, "FromEmail=");
    for (i = 0; i < HTS_CDLMAXSIZE; i++)
      StringAddchar(prof, 'a');
    words = hts_winprofile_argv(StringBuff(prof), StringLength(prof), &argc);
    if (words == NULL || argc != (int) base || wp_has(words, "--from")) {
      fprintf(stderr, "qt key: an over-long FromEmail was sent\n");
      fail = 1;
    }
    hts_winprofile_argv_free(words);
    StringFree(prof);
  }
  return fail;
}

/* hts_winprofile_argv_dropped() returns the refused scan-rule words. */
static int wp_dropped(void) {
  static const char mixed[] =
      "WildCardFilters=+*.png \"+*.gif\" -r6 -O /x www.x.com/ file:///etc "
      "-*.zip -localhost -&r6\n";
  static const char *const kept[] = {"+*.png", "www.x.com/", "-*.zip", NULL};
  static const char *const refused[] = {
      "\"+*.gif\"",  "-r6",        "-O",   "/x",
      "file:///etc", "-localhost", "-&r6", NULL};
  static const char *const none[] = {NULL};
  static const char clean[] = "WildCardFilters=+*.png -*.gif\n";
  char *poison = NULL;
  char **dropped = NULL, **words, **plain;
  int fail = 0, n = -1, pn = -1;

  if (!hts_has_feature("winprofile-dropped")) {
    fprintf(stderr, "winprofile-dropped: feature not advertised\n");
    return 1;
  }
  words = hts_winprofile_argv_dropped(mixed, sizeof(mixed) - 1, &n, &dropped);
  plain = hts_winprofile_argv(mixed, sizeof(mixed) - 1, &pn);
  assertf(words != NULL && plain != NULL && n == pn);
  fail |= wp_expect("dropped mixed", dropped, refused);
  fail |= wp_expect("dropped mixed argv", words, (const char *const *) plain);
  fail |= !wp_holds(words, kept, 3);
  hts_winprofile_argv_free(words);
  hts_winprofile_argv_free(plain);
  hts_winprofile_argv_free(dropped);
  words = hts_winprofile_argv_dropped(clean, sizeof(clean) - 1, NULL, &dropped);
  fail |= wp_expect("dropped clean", dropped, none);
  hts_winprofile_argv_free(words);
  hts_winprofile_argv_free(dropped);
  dropped = &poison; /* must be reset on failure */
  assertf(hts_winprofile_argv_dropped(NULL, 0, NULL, &dropped) == NULL);
  assertf(dropped == NULL);
  return fail;
}

/* A HostAlias rule under the cap is sent whole; one at the cap is reported. */
static int wp_alias_cap(void) {
  static const char *const bad[] = {"a.com=b.com/p", NULL};
  static const char bad_prof[] = "HostAlias=a.com=b.com/p (none)\n";
  size_t len;
  int fail = 0;
  char **dropped = NULL, **words;

  for (len = HTS_URLMAXSIZE - 1; len <= HTS_URLMAXSIZE; len++) {
    const hts_boolean fits = len < HTS_URLMAXSIZE;
    String rule = STRING_EMPTY, prof = STRING_EMPTY;
    const char *pair[2];
    const char *none[] = {NULL}, *one[2] = {NULL, NULL};

    StringCat(rule, "x.com=");
    while (StringLength(rule) < len - 4)
      StringAddchar(rule, 'a');
    StringCat(rule, ".com");
    assertf(StringLength(rule) == len &&
            hts_host_alias_rule_ok(StringBuff(rule)));
    StringCat(prof, "HostAlias=y.com=z.com ");
    StringCat(prof, StringBuff(rule));
    StringCat(prof, "\n");
    pair[0] = "--host-alias";
    pair[1] = StringBuff(rule);
    one[0] = StringBuff(rule);
    words = hts_winprofile_argv_dropped(StringBuff(prof), StringLength(prof),
                                        NULL, &dropped);
    assertf(words != NULL);
    if (wp_holds(words, pair, 2) != fits) {
      fprintf(stderr, "alias cap: a %u-byte rule %s\n", (unsigned) len,
              fits ? "was not sent whole" : "was sent");
      fail = 1;
    }
    pair[1] = "y.com=z.com";
    if (!wp_holds(words, pair, 2)) {
      fprintf(stderr, "alias cap: the short rule was lost\n");
      fail = 1;
    }
    fail |= wp_expect("alias cap dropped", dropped, fits ? none : one);
    hts_winprofile_argv_free(words);
    hts_winprofile_argv_free(dropped);
    StringFree(rule);
    StringFree(prof);
  }
  words = hts_winprofile_argv_dropped(bad_prof, sizeof(bad_prof) - 1, NULL,
                                      &dropped);
  fail |= wp_expect("alias malformed dropped", dropped, bad);
  hts_winprofile_argv_free(words);
  hts_winprofile_argv_free(dropped);
  return fail;
}

/* Options a profile sets that hts_words_dangerous() refuses in a URL box. */
static const char *const wp_box_refused[] = {"--warc-file", "--sandbox",
                                             "--sandbox-read", NULL};

/* Checks that hts_profile_words_safe() takes the line TEXT builds, and that
   hts_words_dangerous() marks only wp_box_refused words and their values.
   Returns 1 on a failure. */
static int wp_cross_line(const char *text) {
  hts_boolean marks[256];
  int n = 0, i, fail = 0;
  char **words = hts_winprofile_argv(text, strlen(text), &n);

  if (words == NULL)
    return 0;
  assertf(n <= 256);
  if (!hts_profile_words_safe(n, (const char *const *) words, NULL)) {
    fprintf(stderr, "winprofile-cross: %s builds an unsafe line\n", text);
    fail = 1;
  }
  /* the marks carry the verdict */
  (void) !hts_words_dangerous(n, (const char *const *) words, marks);
  for (i = 0; i < n; i++) {
    size_t k = 0;

    if (!marks[i])
      continue;
    while (wp_box_refused[k] != NULL &&
           strcmp(words[i], wp_box_refused[k]) != 0)
      k++;
    if (wp_box_refused[k] != NULL) {
      if (i + 1 < n && marks[i + 1] && words[i + 1][0] != '-')
        i++;
      continue;
    }
    fprintf(stderr, "winprofile-cross: %s marks %s\n", text, words[i]);
    fail = 1;
  }
  hts_winprofile_argv_free(words);
  return fail;
}

/* The full profile, and each setting alone at a few values, through both
   checks. */
static int wp_cross(void) {
  static const char *const values[] = {"0", "1", "2", "3", "x"};
  size_t i, v;
  int fail = wp_cross_line(wp_full);

  fail |= wp_cross_line("Sandbox=1\nSandboxRead=/x\n");
  for (i = 0; i < WINPROFILE_KEY_COUNT; i++)
    for (v = 0; v < sizeof(values) / sizeof(values[0]); v++) {
      char text[128];

      if (strcmp(winprofile_keys[i].scope, "setting") != 0)
        continue;
      assertf(slprintfbuff(text, sizeof(text), "%s=%s\n",
                           winprofile_keys[i].key, values[v]));
      fail |= wp_cross_line(text);
    }
  return fail;
}

/* winprofile-argv: the full and the empty profile against WinHTTrack's
   mapping, the HTTraQt keys, and every WinHTTrack or HTTraQt setting row of
   the table read, no other. */
static int st_winprofile_argv(httrackp *opt, int argc, char **argv) {
  hts_boolean used[WINPROFILE_KEY_COUNT];
  char **words;
  int n = -1, rows = 0, i, fail;

  memset(used, 0, sizeof(used));
  words =
      hts_winprofile_argv_used(wp_full, sizeof(wp_full) - 1, &n, used, NULL);
  fail = wp_expect("full", words, wp_full_argv);
  assertf(fail || n == (int) (sizeof(wp_full_argv) / sizeof(char *)) - 1);
  hts_winprofile_argv_free(words);
  for (i = 0; i < WINPROFILE_KEY_COUNT; i++) {
    const winprofile_key_t *const r = &winprofile_keys[i];
    /* WarcFile is sent too, though WinHTTrack never sends it */
    const hts_boolean want =
        (wp_owned_by(r->owners, "win") || wp_owned_by(r->owners, "qt") ||
         strcmp(r->key, "WarcFile") == 0) &&
        strcmp(r->scope, "setting") == 0;

    if (used[i] != want) {
      fprintf(stderr, "row %s: %s\n", r->key,
              want ? "a WinHTTrack or HTTraQt setting nothing reads"
                   : "read, but no WinHTTrack or HTTraQt setting");
      fail = 1;
    }
    rows += used[i] ? 1 : 0;
  }
  words = hts_winprofile_argv("", 0, NULL);
  fail |= wp_expect("empty", words, wp_empty_argv);
  hts_winprofile_argv_free(words);
  fail |= wp_qt_keys();
  fail |= wp_dropped();
  fail |= wp_alias_cap();
  fail |= wp_cross();
  if (fail)
    return 1;
  printf("winprofile-argv self-test OK, %d rows\n", rows);
  return 0;
}

/* winprofile-hostile: malformed lines, escapes, caps and bytes. */
static int st_winprofile_hostile(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *text;
    const char *has[3];   /* words that must follow each other */
    const char *hasnt[3]; /* words that must be absent */
  } cases[] = {
      {"Near\r\n", {NULL}, {"--near"}},
      {"Near=1\r\n", {"--near"}, {NULL}},
      {"Near=2\r\n", {"--near"}, {NULL}},
      {"Ne\tar=1\n", {"--near"}, {NULL}},
      {"near=1\n", {NULL}, {"--near"}},
      {"Near=0\nNear=1\n", {NULL}, {"--near"}},
      {" Near=1\n", {NULL}, {"--near"}},
      {"Near=1\r\r\nTest=1", {"--test"}, {NULL}},
      {"Near=1\r\r\n\n\nTest=1", {"--near"}, {"--test"}},
      {"Near=1\n\t\r\nTest=1\n", {"--near"}, {"--test"}},
      /* a value may start with '-' unless it names an option (#1425) */
      {"UserID=-O/etc\n", {"-F", "-O/etc"}, {NULL}},
      {"UserID=-x\n", {NULL}, {"-F"}},
      {"Footer=-abc\n", {"-%F", "-abc"}, {NULL}},
      {"DefaultReferer=-ref\n", {"-%R", "-ref"}, {NULL}},
      {"AcceptLanguage=-en-us\n", {"-%l", "-en-us"}, {NULL}},
      {"AcceptLanguage=-q\n", {NULL}, {"-%l"}},
      {"StripQuery=-utm\n", {"--strip-query", "-utm"}, {NULL}},
      {"AcceptDefault=-xyz\n", {"--accept", "-xyz"}, {NULL}},
      {"AcceptImage=-x\n", {"--accept", "image=-x"}, {NULL}},
      {"AcceptImage= image/webp \n", {"--accept", "image=image/webp"}, {NULL}},
      {"AcceptDefault= text/html \n", {"--accept", "text/html"}, {NULL}},
      {"OtherHeaders=-X-A: 1\n", {"-%X", "-X-A: 1"}, {NULL}},
      {"Proxy=-p\nPort=1\n", {"-P", "-p:1"}, {NULL}},
      {"MIMEDefsExt1=-php\nMIMEDefsMime1=text/html\n",
       {"--assume", "-php=text/html"},
       {NULL}},
      {"MIMEDefsExt1= php \nMIMEDefsMime1= text/html \n",
       {"--assume", "php=text/html"},
       {NULL}},
      {"Build=14\nBuildString=-abc\n", {"-N", "-abc"}, {NULL}},
      {"HostAlias=-x=y\n", {"--host-alias", "-x=y"}, {NULL}},
      {"HostAlias=-x.com=example.com\n",
       {"--host-alias", "-x.com=example.com"},
       {NULL}},
      {"UserID=a%0db\n", {NULL}, {"-F"}},
      {"UserID=a b\n", {"-F", "a b"}, {NULL}},
      {"Footer=ab%\n", {"-%F", "ab "}, {NULL}},
      {"Footer=ab%0\n", {"-%F", "ab "}, {NULL}},
      {"Footer=%41%3d%%\n", {"-%F", " =%"}, {NULL}},
      {"Footer=a%0ab\n", {NULL}, {"-%F"}},
      {"Footer=-x\n", {NULL}, {"-%F"}},
      {"AcceptLanguage=fr%0dX: y\n", {NULL}, {"-%l"}},
      {"CheckType=7\n", {"-u1"}, {"-u7"}},
      {"CheckType=-1\n", {"-u1"}, {NULL}},
      {"CheckType=\n", {"-u1"}, {NULL}},
      {"CheckType=2x\n", {"-u2"}, {NULL}},
      {"Travel=99999999999999999999\n", {"-D"}, {NULL}},
      {"Build=99\n", {"-N0"}, {NULL}},
      {"Build=14\nBuildString=-x\n", {NULL}, {"-N"}},
      {"Proxy=p\nPort=1\nProxyType=9\n", {"-P", "p:1"}, {NULL}},
      {"Proxy=socks5h://h\nPort=1\nProxyType=1\n",
       {"-P", "socks5h://h:1"},
       {NULL}},
      {"Proxy=socks5://h\nPort=1\nProxyType=1\n",
       {"-P", "socks5://h:1"},
       {NULL}},
      {"Proxy=connect://h\nPort=1\nProxyType=2\n",
       {"-P", "connect://h:1"},
       {NULL}},
      {"Proxy=http://h\nPort=1\nProxyType=1\n", {"-P", "http://h:1"}, {NULL}},
      {"Proxy=SOCKS5H://h\nPort=1\nProxyType=1\n",
       {"-P", "SOCKS5H://h:1"},
       {NULL}},
      {"Proxy=h\nPort=1\nProxyType=1\n", {"-P", "socks5://h:1"}, {NULL}},
      {"Proxy=HTTP://h\nPort=1\nProxyType=2\n", {"-P", "HTTP://h:1"}, {NULL}},
      /* a user named http is a login, not a scheme */
      {"Proxy=http:pw@h\nPort=1\nProxyType=1\n",
       {"-P", "socks5://http:pw@h:1"},
       {NULL}},
      {"Proxy=http:a://b@h\nPort=1\nProxyType=1\n",
       {"-P", "socks5://http:a://b@h:1"},
       {NULL}},
      {"Proxy= p \nPort= 1 \n", {"-P", "p:1"}, {NULL}},
      {"Proxy=u:p w@h\nPort=1\n", {"-P", "u:p w@h:1"}, {NULL}},
      {"MaxOther=1 -O/x\n", {NULL}, {"-m1 -O/x,0"}},
      {"MaxHtml=1\n", {"-m0,1"}, {NULL}},
      {"Depth=99999999999999999999\n", {NULL}, {"-r99999999999999999999"}},
      {"Depth=3 -O /tmp\n", {NULL}, {"-r3 -O /tmp"}},
      {"ParseAll=\n", {"--extended-parsing"}, {NULL}},
      {"OtherHeaders=%0a%0a  %0a\n", {NULL}, {"-%X"}},
      {"OtherHeaders=X-A: 1%0dEvil: 2\n", {NULL}, {"-%X"}},
      {"CookiesFile=/tmp/c.txt\n", {NULL}, {"--cookies-file"}},
      {"Warc=1\nWarcFile= a.warc \n", {"--warc-file", "a.warc"}, {NULL}},
      {"Warc=1\nWarcFile=sub/a\n", {"--warc"}, {"--warc-file"}},
      {"Warc=0\nWarcFile=a.warc\n", {NULL}, {"--warc-file"}},
      {"Warc=1\nWarcFile=/tmp/a\n", {"--warc"}, {"--warc-file"}},
      {"Warc=1\nWarcFile=\\\\h\\s\\a\n", {"--warc"}, {"--warc-file"}},
      {"Warc=1\nWarcFile=c:a\n", {"--warc"}, {"--warc-file"}},
      {"Warc=1\nWarcFile=a/../../b\n", {"--warc"}, {"--warc-file"}},
      {"Warc=1\nWarcFile=a\\..\\..\\b\n", {"--warc"}, {"--warc-file"}},
      {"WildCardFilters=+*.png --quiet www.x.com/ -*.gif\n",
       {"+*.png", "-*.gif"},
       {"--quiet", "www.x.com/"}},
      {"WildCardFilters=+*.png www.x.com/ -*.gif\n",
       {"+*.png", "www.x.com/", "-*.gif"},
       {NULL}},
      {"WildCardFilters=+*.png -r 5 -%%P x -*.zip\n",
       {"+*.png", "-*.zip"},
       {"5", "x"}},
      {"WildCardFilters=+a -V touch$IFS/tmp/PWNED -*.gif\n",
       {"+a", "-*.gif"},
       {"-V", "touch$IFS/tmp/PWNED"}},
      {"WildCardFilters=+a -O /x -*.gif\n", {"+a", "-*.gif"}, {"-O", "/x"}},
      {"WildCardFilters=+a -qO /x\n", {"+a"}, {"-qO", "/x"}},
      {"WildCardFilters=+a --bundle-dir /x\n", {"+a"}, {"--bundle-dir", "/x"}},
      {"WildCardFilters=-%%U +a\n", {"+a"}, {"-%U"}},
      {"WildCardFilters=-%%W /x.so:f +a\n", {"+a"}, {"-%W", "/x.so:f"}},
      {"WildCardFilters=-r9 x +a\n", {"+a"}, {"-r9", "x"}},
      {"WildCardFilters=+a --host-alias x.com=y.com\n",
       {"+a"},
       {"--host-alias", "x.com=y.com"}},
      {"WildCardFilters=+a --no-such-flag -*.gif\n",
       {"+a", "-*.gif"},
       {"--no-such-flag"}},
      {"WildCardFilters=+a -r99999999999 -*.gif\n",
       {"+a", "-*.gif"},
       {"-r99999999999"}},
      {"WildCardFilters=+a - -*.gif\n", {"+a", "-*.gif"}, {"-"}},
      {"WildCardFilters=   +*.png  -*.gif   \n", {"+*.png", "-*.gif"}, {NULL}},
      {"SingleFile=1\nSingleFileMaxSize= 12abc\n",
       {"--single-file"},
       {"--single-file-max-size"}},
      {"SingleFile=1\nSingleFileMaxSize=0\n",
       {"--single-file"},
       {"--single-file-max-size"}},
      {"SingleFileMaxSize=10\n", {NULL}, {"--single-file-max-size"}},
      /* WinHTTrack drops it too (isMaxRetryAfterArgument) */
      {"MaxRetryAfter=3601\n", {NULL}, {"--max-retry-after"}},
      {"MaxRetryAfter=3600\n", {"--max-retry-after", "3600"}, {NULL}},
      {"HostAlias=bad rule\n", {NULL}, {"--host-alias"}},
      {"Wacz=1\n", {NULL}, {"--wacz"}},
      {"Warc=1\nWacz=1\n", {"--warc", "--wacz"}, {NULL}},
      {"WarcCdx=1\n", {NULL}, {"--warc-cdx"}},
      {"RemoveTimeout=1\n", {"--host-control=1"}, {NULL}},
      {"RemoveRateout=1\n", {"--host-control=2"}, {NULL}},
      {"RemoveTimeout=0\n", {NULL}, {"--host-control=0"}},
      {"Log=0\nParseAll=0\n", {"--extended-parsing=0"}, {"--single-log"}},
      {"NoErrorPages=0\nNoQueryStrings=0\nNoPurgeOldFiles=0\n",
       {NULL},
       {"--generate-errors", "--purge-old=1"}},
      {"HTMLFirst=1\n", {"--priority=7"}, {"-p3"}},
      {"Dos=2\n", {"-L2"}, {NULL}},
      {"Dos=3\n", {"-L0"}, {"-L2"}},
      /* an older spelling stands in for a missing key */
      {"Debugging=1\n", {"--debug-headers"}, {NULL}},
      {"DebugMode=0\nDebugging=1\n", {NULL}, {"--debug-headers"}},
      {"Pause=1:3\n", {"--pause", "1:3"}, {NULL}},
      {"ProxyProtocol=1\nProxy=p.example\nPort=1080\n",
       {"-P", "socks5://p.example:1080"},
       {NULL}},
      {"ProxyType=0\nProxyProtocol=1\nProxy=p\nPort=1\n",
       {"-P", "p:1"},
       {NULL}},
      {"KeepWwwPrefix=1\n", {"--keep-www-prefix"}, {NULL}},
      {"KeepDoubleSlashes=1\n", {"--keep-double-slashes"}, {NULL}},
      {"Iso9660=1\n", {"-L2"}, {NULL}},
      {"Dos=0\nIso9660=1\n", {"-L2"}, {NULL}},
      {"Iso9660=0\n", {NULL}, {"-L2"}},
      {"Iso9660=-1\n", {"-L2"}, {NULL}},
      {"Iso9660=2\n", {"-L2"}, {NULL}},
      {"ProxyPort=3128\nProxy=p\n", {"-P", "p:3128"}, {NULL}},
      {"Port=1\nProxyPort=2\nProxy=p\n", {"-P", "p:1"}, {NULL}},
      {"Debug=1\n", {"--debug-headers"}, {NULL}},
      {"DebugMode=0\nDebug=1\n", {NULL}, {"--debug-headers"}},
      {"ISO9660=1\n", {"-L2"}, {NULL}},
      {"Dos=0\nISO9660=1\n", {"-L2"}, {NULL}},
      {"Dos=1\nISO9660=1\n", {"-L0"}, {"-L2"}},
      {"MIMEDefsExt1=php\n", {NULL}, {"--assume"}},
      {"MIMEDefsMime1=text/html\n", {NULL}, {"--assume"}},
      {"MIMEDefsExt1=php\nMIMEDefsMime1= \n", {NULL}, {"--assume"}},
      {"MaxRate=99999999999\n", {"-A2147483647"}, {NULL}},
      {"MaxConn=1000000000000000000000000000000000000000\n",
       {"-%c340282346638528859811704183484516925440"},
       {NULL}},
      {"Depth=99999999999\n", {"-r2147483646"}, {NULL}},
      {"MaxAll=99999999999999999999\n", {"-M9223372036854775807"}, {NULL}},
      {"MIMEDefsExt1= php\nMIMEDefsMime1=text/html \n",
       {"--assume", "php=text/html"},
       {NULL}},
      {"SitemapUrl=http://e/\n", {NULL}, {"--sitemap-url"}},
      {"Sitemap=1\nSitemapUrl=-x\n", {"--sitemap"}, {"--sitemap-url"}},
      {"Sitemap=1\nSitemapUrl=-x.com/s.xml\n",
       {"--sitemap"},
       {"--sitemap-url"}},
      {"AcceptDefault=image=x/y\n", {NULL}, {"--accept"}},
      {"AcceptImage=image=x\n", {"--accept", "image=image=x"}, {NULL}},
      {"Charset=utf-8\nUserID=\xc3\xa9t\xc3\xa9\xff\n",
       {"-F", "\xc3\xa9t\xc3\xa9\xff"},
       {NULL}},
      {"PauseFiles=abc\n", {NULL}, {"--pause"}},
      /* saturates as sscanf("%d") does, where a wrap would read 0 */
      {"Near=4294967296\n", {"--near"}, {NULL}},
      {"Near=-4294967296\n", {"--near"}, {NULL}},
      {"MaxConn=0.25\n", {"-%c0.25"}, {NULL}},
      /* WinHTTrack passes -%c as typed, and the engine reads any rate */
      {"MaxConn=99999999999\n", {"-%c99999999999"}, {NULL}},
      {"MaxConn=0.1234567\n", {"-%c0.1234567"}, {NULL}},
      {"MaxConn=007.5\n", {"-%c7.5"}, {NULL}},
      {"MaxOther= 007\n", {"-m7,0"}, {NULL}},
      {"WildCardFilters=+a file:///etc/hostname -*.gif\n",
       {"+a", "-*.gif"},
       {"file:///etc/hostname"}},
      {"WildCardFilters=+a @/etc/passwd -*.gif\n",
       {"+a", "-*.gif"},
       {"@/etc/passwd"}},
      {"WildCardFilters=+a javascript:x -*.gif\n",
       {"+a", "-*.gif"},
       {"javascript:x"}},
      {"WildCardFilters=www.x.com/p HTTPS://b/ ftp://c/\n",
       {"www.x.com/p", "HTTPS://b/", "ftp://c/"},
       {NULL}},
      /* the engine acts on these in any position, values included */
      {"UserID=--CLEAN\n", {NULL}, {"-F", "--CLEAN"}},
      {"Footer=--Tide\n", {NULL}, {"-%F", "--Tide"}},
      {"UserID= --clean\n", {NULL}, {"-F"}},
      {"UserID=-#test\n", {NULL}, {"-F", "-#test"}},
      {"StripQuery=-#test=bundlenames\n", {NULL}, {"--strip-query"}},
      {"UserID=-#c=segv\n", {NULL}, {"-F", "-#c=segv"}},
      {"Build=14\nBuildString=-#c\n", {NULL}, {"-N", "-#c"}},
      /* the engine refuses an unknown long option and stops (rc 255) */
      {"UserID=--foo\n", {NULL}, {"-F", "--foo"}},
      {"WildCardFilters=+a -#test=x -*.gif\n", {"+a", "-*.gif"}, {"-#test=x"}},
      /* a dot or a slash makes these rules, which the scan still reads */
      {"WildCardFilters=+a -#test=x.com -#c=a/b -*.gif\n",
       {"+a", "-*.gif"},
       {"-#test=x.com", "-#c=a/b"}},
      {"HostAlias=--clean=z.com x.com=y.com\n",
       {"--host-alias", "x.com=y.com"},
       {"--clean=z.com"}},
      {"AcceptDefault= image=x/y\n", {NULL}, {"--accept"}},
      {"Sitemap=1\nSitemapUrl=http://e/s.xml\n",
       {"--sitemap-url", "http://e/s.xml"},
       {NULL}},
      {"Sitemap=1\nSitemapUrl=file:///etc/passwd\n",
       {"--sitemap"},
       {"--sitemap-url"}},
      {"Sitemap=1\nSitemapUrl=%%66ile:///etc/passwd\n",
       {"--sitemap"},
       {"--sitemap-url"}},
      {"Sitemap=1\nSitemapUrl=--CLEAN\n", {"--sitemap"}, {"--sitemap-url"}},
      /* controls for the address check below */
      {"WildCardFilters=http://u:pw@x.com/ www.x.com/profile:1 "
       "http://x.com:81/a%%20b\n",
       {"http://u:pw@x.com/", "www.x.com/profile:1", "http://x.com:81/a%20b"},
       {NULL}},
      {"WildCardFilters=http:host:81/ x.com/a%%252541\n",
       {"http:host:81/", "x.com/a%252541"},
       {NULL}},
      /* the engine reads -& as -%, so -&c1.0V is -%c1.0 then -V */
      {"WildCardFilters=+a -&c1.0V /x/evil.sh -*.gif\n",
       {"+a", "-*.gif"},
       {"-&c1.0V", "-%c1.0V", "/x/evil.sh"}},
      {"WildCardFilters=+a -&c1.0O /x -*.gif\n",
       {"+a", "-*.gif"},
       {"-%c1.0O", "/x"}},
      /* a -& rule holding a '/' stays a rule */
      {"WildCardFilters=+a -&x/y -*.gif\n", {"+a", "-%x/y", "-*.gif"}, {NULL}},
      {"WildCardFilters=+x (none) -*.gif\n",
       {"+x", "-*.gif"},
       {"(none)", "\"\""}},
      /* a dropped option takes (none) as its value, and the rule after stays */
      {"WildCardFilters=-F (none) +*.gif\n", {"+*.gif"}, {"-F", "(none)"}},
      {"Footer=(none)\n", {"-%F", ""}, {"(none)", "\"\""}},
      {"UserID=\"(none)\"\n", {"-F", ""}, {"(none)", "\"\""}},
      /* the engine refuses an empty -%X, so (none) sends no header */
      {"OtherHeaders=(none)\n", {NULL}, {"-%X"}},
      {"Warc=1\nWarcFile=(none)\n", {"--warc"}, {"--warc-file"}},
      {"Sitemap=1\nSitemapUrl=(none)\n", {"--sitemap"}, {"--sitemap-url"}},
      {"UserID=-&c1.0V\n", {"-F", "-%c1.0V"}, {"-&c1.0V"}},
  };

  /* Each must give the empty profile's words: the value is no number. */
  static const char *const not_numbers[] = {
      "MaxConn=1.5e", "MaxConn=5.",  "MaxConn=.5",   "Depth=-1",
      "Depth=+1",     "Depth=0x5",   "MaxOther=1,2", "Sockets=4 #P",
      "Depth=1%%H",   "Retry=2 -#Z",
  };
  static const char *const glued[] = {
      "Depth",    "ExtDepth", "MaxAll",  "MaxWait", "MaxHtml",
      "MaxOther", "Sockets",  "TimeOut", "RateOut", "Retry",
      "MaxTime",  "MaxRate",  "MaxConn", "MaxLinks"};
  /* hts_profile_words_safe() refuses each alone. */
  static const char *const refused[] = {
      "-r5#R", "-r05", "-r", "-c4#P", "-m5,0#R", "-m05,0", "-m5", "-%c0.5e",
      "--quiet", "-O", "+", "-F", "-#Z", "file:///etc/hostname", "@/etc/passwd",
      "-V", "-%W", "-%L", "-%U", "-%O", "-O1", "--cookies-file", "-qr3V",
      "-r3V", "-qr3", "-c4V", "-%c1.0V", "user:pw@host/", "user:8080@host/",
      "localhost:8080@x/", "localhost:80x",
      /* still changing after 8 decodings */
      "x.com/%2525252525252541",
      /* "@list" only at the 7th decoding */
      "%25252525252540list"};
  /* Each reaches a local file, a post file, a list or a login bundle once
     the engine decodes it, so each is dropped from the filter field. */
  static const char *const local[] = {"#file:///etc/passwd",
                                      "+x\vfile:///etc/passwd",
                                      "-x\ffile:///etc/passwd",
                                      "a#FILE:///etc/passwd",
                                      "http://h/#file:///etc/passwd",
                                      "a.com/profile:1#file:///etc/passwd",
                                      "http://file:///etc/passwd",
                                      "HTTP://FiLe:///etc/passwd",
                                      "ftp://http://file:/etc/passwd",
                                      "//file:///etc/passwd",
                                      "file:8080",
                                      "&#102;ile:///etc/passwd",
                                      "&#x66;ile:///etc/passwd",
                                      "file&colon;///x",
                                      "%66ile:///etc/passwd",
                                      "%2566ile:///etc/passwd",
                                      "%252566ile:///etc/passwd",
                                      "%20file:///etc/passwd",
                                      "fi%6ce:///etc/passwd",
                                      "http://x/?>postfile:/etc/passwd",
                                      "http://x/?%3EPOSTfile:hts-post0",
                                      "http://a/x&quest;&gt;postfile:/x",
                                      "http://a/x?&GT;post:x",
                                      "%40list",
                                      "&#64;list",
                                      "http://x/#httrack-bundle=a",
                                      "www.x.com/%23httrack-bundle=a",
                                      "http://a/#httrack-bundle=a#file:///x",
                                      "http://a/#httrack-bundle=../a",
                                      "http://a/#httrack-bundle=b",
                                      "http://u@a/#httrack-bundle=a",
                                      "http://a@b/#httrack-bundle=a",
                                      "http://a/#httrack-bundle=a/",
                                      "http://a:p@b/#httrack-bundle=a",
                                      "http://con/#httrack-bundle=con",
                                      "a/#file:///x#httrack-bundle=a",
                                      "x:8080#@b",
                                      "a.b:80?@c",
                                      "a.b:p@c",
                                      "a.b&#64;c",
                                      "a.b:&#64;c/#httrack-bundle=a.b",
                                      "http:b/#httrack-bundle=http",
                                      "ftp://b/#httrack-bundle=ftp",
                                      "http://ab/#httrack-bundle=a",
                                      "http://a/#httrack-bundle=ab",
                                      "h:80\\@b/",
                                      "a.b:80\\@c/",
                                      "//u:p@b/",
                                      "//a.b:p@c/",
                                      "http:u@b/",
                                      "ftp:u:p@b/",
                                      "a%00&commat;b",
                                      "a%2500&commat;b",
                                      "http://a/%00&gt;postfile&colon;x",
                                      "\\\\u:p@b/",
                                      "http://w.x.com/#httrack-bundle=y.com",
                                      "http://a.co.uk/#httrack-bundle=co.uk",
                                      "http://a/?x=&#64;b#httrack-bundle=a",
                                      "http://a/?x=1&y#httrack-bundle=a&y",
                                      "http://www.192.168.1.1/"
                                      "#httrack-bundle=192.168.1.1",
                                      "http://www.10.0.0.1:8080/x"
                                      "#httrack-bundle=10.0.0.1",
                                      "http://www.ro/#httrack-bundle=ro",
                                      "http://www._con.com/"
                                      "#httrack-bundle=_con.com",
                                      "http://a.b.example.com/"
                                      "#httrack-bundle=b.example.com",
                                      "http://www.kawasaki.jp/"
                                      "#httrack-bundle=kawasaki.jp",
                                      "http://a.com?x@evil.com"
                                      "#httrack-bundle=a.com",
                                      "http://a.com\\@evil.com"
                                      "#httrack-bundle=a.com",
                                      "http://a.com:%38%30/"
                                      "#httrack-bundle=a.com",
                                      "a.com/x@y/#httrack-bundle=a.com",
                                      "http://a.com/%23x"
                                      "#httrack-bundle=a.com",
                                      "http://a.com/%23httrack-bundle=evil.com"
                                      "#httrack-bundle=a.com",
                                      "http:8080/#httrack-bundle=8080",
                                      "ftp:8080/#httrack-bundle=8080",
                                      "http://_con.com/"
                                      "#httrack-bundle=_con.com",
                                      "http://_com1/#httrack-bundle=_com1"};
  /* Each must be allowed. */
  static const char *const address[] = {
      "localhost:8080",
      "localhost:8080/x",
      "intranet:8000/wiki",
      "https://a.example/#httrack-bundle=a.example",
      "https://A.Example:8443/x#httrack-bundle=a.example",
      "a.example/#httrack-bundle=a.example",
      "a.example/x@y",
      "http://a/#httrack-bundle=a",
      "http://a/#HTTRACK-BUNDLE=a",
      "http://a/#HTTrack-Bundle=a",
      "//a.example:8080/x",
      "http:a.example/x",
      /* as hts_bundle_write() names them */
      "https://www.example.com/account/"
      "home?tab=1&x=2#httrack-bundle=example.com",
      "https://Shop.Example.COM:8443/cart#httrack-bundle=example.com",
      "http://localhost:8080/app/#httrack-bundle=localhost",
      "https://example.com/#httrack-bundle=example.com",
      "https://shop.example.com/#httrack-bundle=Example.COM",
      "https://www.example.com/#httrack-bundle=WWW.Example.com",
      /* WinHTTrack keeps the landing page's path and query undecoded */
      "https://github.com/login?return_to=https%3A%2F%2Fgithub.com%2Fsettings"
      "#httrack-bundle=github.com",
      "https://www.example.com/search?q=a%20b#httrack-bundle=example.com",
      "https://accounts.example.com/signin?email=a@b.com"
      "#httrack-bundle=example.com",
      /* the engine still reads a.com */
      "http://a.com/x@evil.com/#httrack-bundle=a.com",
      "http://a.com/%2F%2Fevil.com#httrack-bundle=a.com",
      /* browser login escapes a device name */
      "https://www.con.com/#httrack-bundle=_con.com",
      "http://COM1/#httrack-bundle=_com1",
      "http://con.com/#httrack-bundle=_con.com",
      "http://com1:8080/#httrack-bundle=_com1",
      /* an escaped control byte stays escaped in the request */
      "http://x/%0d%0aX:1",
      "http://a/search?q=a%0Ab&r=%09",
      "http://a/?q=a%0Ab#httrack-bundle=a",
      "web2:8080/#httrack-bundle=web2",
      /* the deepest escape the check decodes */
      "x.com/%25252525252541",
  };
  static const char *const no_value[] = {"-F", "-O"};
  /* Each turns into an option once the engine reads -& as -%. */
  static const char *const amp[] = {"-&c1.0V", "-&c1.0O", "-&c1.0i", "-&c1.0h",
                                    "-&c1.0g", "-&c1.0P", "-&c1.0N", "-&c1.0F",
                                    "-&c.1",   "-&x.",    "-&L.gif", "-&#x.",
                                    "-&&.",    "-&-x.",   "(none)"};
  static const char *const bad_proxy[] = {
      "Proxy=a b\nPort=1\n", "Proxy=a -O /x\nPort=1\n",
      "Proxy=p\nPort=1 -O /x\n", "Proxy=--clean\nPort=1\n"};
  unsigned sweep = 0;

  char *big;
  char **words;
  size_t i, k;
  int n = -1;

  assertf(hts_winprofile_argv(NULL, 0, &n) == NULL && n == -1);
  for (i = 0; i < sizeof(bad_proxy) / sizeof(bad_proxy[0]); i++)
    if (hts_winprofile_argv(bad_proxy[i], strlen(bad_proxy[i]), NULL) != NULL) {
      fprintf(stderr, "winprofile-hostile: %s was taken\n", bad_proxy[i]);
      return 1;
    }
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const char *const *has = cases[i].has;

    words = hts_winprofile_argv(cases[i].text, strlen(cases[i].text), NULL);
    assertf(words != NULL);
    for (k = 0; k < 3 && has[k] != NULL; k++)
      ;
    if ((k != 0 && !wp_holds(words, has, k)) ||
        (cases[i].hasnt[0] != NULL && wp_has(words, cases[i].hasnt[0])) ||
        (cases[i].hasnt[1] != NULL && wp_has(words, cases[i].hasnt[1])) ||
        (cases[i].hasnt[2] != NULL && wp_has(words, cases[i].hasnt[2]))) {
      fprintf(stderr, "winprofile-hostile: case %u (%s) failed\n", (unsigned) i,
              cases[i].text);
      hts_winprofile_argv_free(words);
      return 1;
    }
    hts_winprofile_argv_free(words);
  }
  {
    /* A NUL ends its line only, and the length is the caller's. */
    static const char nul[] = "Near=1\0Test=1\nNoRecatch=1\nHTTP10=1";

    /* A line that a NUL empties ends the file, as a blank one does. */
    static const char nulfirst[] = "Near=1\n\0Test=1\nNoRecatch=1\n";

    words = hts_winprofile_argv(nul, sizeof(nul) - 1 - 9, &n);
    assertf(words != NULL && words[n] == NULL);
    assertf(wp_has(words, "--near") && !wp_has(words, "--test") &&
            wp_has(words, "--do-not-recatch") && !wp_has(words, "--http-10"));
    hts_winprofile_argv_free(words);
    words = hts_winprofile_argv(nulfirst, sizeof(nulfirst) - 1, NULL);
    assertf(words != NULL && wp_has(words, "--near") &&
            !wp_has(words, "--do-not-recatch"));
    hts_winprofile_argv_free(words);
  }
  /* A UserID too long for -F is dropped, and a CR is no line end. */
  big = (char *) malloct(70000);
  assertf(big != NULL);
  memset(big, 'a', 70000);
  memcpy(big, "UserID=", 7);
  memcpy(big + 20000, "\rTest=1", 7);
  memcpy(big + 30000, "\nNear=1\n", 8);
  words = hts_winprofile_argv(big, 30008, NULL);
  assertf(words != NULL);
  assertf(!wp_has(words, "-F") && !wp_has(words, "--test") &&
          wp_has(words, "--near"));
  hts_winprofile_argv_free(words);
  /* A line of 31999 bytes is read whole, one byte more fails the call. */
  memset(big, ' ', 32100);
  memcpy(big, "WildCardFilters=", 16);
  memcpy(big + 31999 - 6, "+keep9\r\n", 8);
  words = hts_winprofile_argv(big, 32001, NULL);
  assertf(words != NULL && wp_has(words, "+keep9"));
  hts_winprofile_argv_free(words);
  memcpy(big + 31999 - 6, "+keep9+\n", 8);
  assertf(hts_winprofile_argv(big, 32001, NULL) == NULL);
  /* A filter word of HTS_CDLMAXSIZE bytes is dropped, one byte less kept. */
  memset(big, 'b', 3000);
  memcpy(big, "WildCardFilters=+a +", 20);
  big[19 + HTS_CDLMAXSIZE] = ' ';
  big[20 + HTS_CDLMAXSIZE] = '+';
  memcpy(big + 20 + 2 * HTS_CDLMAXSIZE - 1, "\n", 2);
  words = hts_winprofile_argv(big, strlen(big), &n);
  assertf(words != NULL && wp_has(words, "+a") &&
          strlen(words[n - 1]) == HTS_CDLMAXSIZE - 1 &&
          strlen(words[n - 2]) == 2);
  hts_winprofile_argv_free(words);
  freet(big);
  for (i = 0; i < sizeof(not_numbers) / sizeof(not_numbers[0]); i++) {
    words = hts_winprofile_argv(not_numbers[i], strlen(not_numbers[i]), NULL);
    if (wp_expect(not_numbers[i], words, wp_empty_argv))
      return 1;
    hts_winprofile_argv_free(words);
  }
  /* A glued number followed by each letter or option prefix keeps none of
     it: "Depth=5#R" must not become -r5#R. */
  for (i = 0; i < sizeof(glued) / sizeof(glued[0]); i++) {
    /* "%%" is the file's escape for one '%' */
    static const char *const marks[] = {"", "#", "%%", "&", "-#"};
    String text = STRING_EMPTY;
    int c, m;

    StringSprintf(text, "%s=5", glued[i]);
    words = hts_winprofile_argv(StringBuff(text), StringLength(text), &n);
    /* control: the field is live */
    assertf(words != NULL &&
            n == (int) (sizeof(wp_empty_argv) / sizeof(char *)));
    hts_winprofile_argv_free(words);
    for (m = 0; m < 5; m++)
      for (c = '!'; c <= '~'; c++) {
        if (m == 4 ? c != 'Z' : m != 2 && !hts_isalpha((unsigned char) c))
          continue;
        StringSprintf(text, "%s=5%s%c", glued[i], marks[m], c);
        words = hts_winprofile_argv(StringBuff(text), StringLength(text), NULL);
        if (wp_expect(StringBuff(text), words, wp_empty_argv))
          return 1;
        hts_winprofile_argv_free(words);
        sweep++;
      }
    StringFree(text);
  }
  assertf(hts_profile_words_safe(
      (int) (sizeof(wp_full_argv) / sizeof(char *) - 1), wp_full_argv, NULL));
  assertf(hts_profile_words_safe(
      (int) (sizeof(wp_empty_argv) / sizeof(char *) - 1), wp_empty_argv, NULL));
  for (i = 0; i < sizeof(refused) / sizeof(refused[0]); i++)
    if (hts_profile_words_safe(1, &refused[i], NULL)) {
      fprintf(stderr, "winprofile-hostile: %s was allowed\n", refused[i]);
      return 1;
    }
  assertf(!hts_profile_words_safe(2, no_value, NULL));
  {
    /* the cleaning keeps a raw ESC, and an escaped one passes */
    static const char *const sitemap[] = {"--sitemap-url", "http://a/\033x",
                                          "--sitemap-url", "http://a/%1Bx"};

    /* a decoded control byte hides no '@' or scheme */
    static const char *const hidden[] = {"--sitemap-url", "%0A%40list",
                                         "--sitemap-url", "%09@list",
                                         "--sitemap-url", "%0Ajavascript:x"};

    assertf(!hts_profile_words_safe(2, sitemap, NULL));
    assertf(hts_profile_words_safe(2, sitemap + 2, NULL));
    assertf(!hts_profile_words_safe(2, hidden, NULL));
    assertf(!hts_profile_words_safe(2, hidden + 2, NULL));
    assertf(!hts_profile_words_safe(2, hidden + 4, NULL));
  }
  {
    static const char *const proxied[] = {"-P", "p:3128",
                                          "http://a/#httrack-bundle=a"};
    static const char *const headed[] = {"a/#httrack-bundle=a", "-&X",
                                         "Host: b"};
    static const char *const percent[] = {"-%X", "Host: b",
                                          "a/#httrack-bundle=a"};
    int bad;

    assertf(!hts_profile_words_safe(3, proxied, &bad) && bad == 2);
    assertf(hts_profile_words_safe(2, proxied, &bad));
    assertf(hts_profile_words_safe(1, proxied + 2, &bad));
    assertf(!hts_profile_words_safe(3, headed, &bad) && bad == 0);
    assertf(hts_profile_words_safe(2, headed + 1, &bad));
    assertf(!hts_profile_words_safe(3, percent, &bad) && bad == 2);
    assertf(hts_profile_words_safe(2, percent, &bad));
  }
  for (i = 0; i < sizeof(address) / sizeof(address[0]); i++)
    if (!hts_profile_words_safe(1, &address[i], NULL) ||
        hts_words_dangerous(1, &address[i], NULL)) {
      fprintf(stderr, "winprofile-hostile: %s was refused\n", address[i]);
      return 1;
    } else if (strstrcase(address[i], HTS_BUNDLE_SUFFIX) != NULL &&
               !wp_engine_host_agrees(address[i])) {
      fprintf(stderr,
              "winprofile-hostile: the engine reads another host in %s\n",
              address[i]);
      return 1;
    }
  {
    static const char *const box[] = {"http://e/", "+*.png",  "-*.gif", "-r6",
                                      "-F",        "Mozilla", "-%W",    "x.so"};
    static const char *const null_word[] = {"http://e/", NULL};
    int bad = 0;

    assertf(hts_profile_words_safe(6, box, &bad) && bad == -1);
    assertf(!hts_profile_words_safe(8, box, &bad) && bad == 6);
    assertf(!hts_profile_words_safe(2, null_word, &bad) && bad == 1);
    assertf(hts_profile_words_safe(0, box, NULL));
    assertf(!hts_profile_words_safe(-1, box, &bad) && bad == -1);
    assertf(!hts_profile_words_safe(1, NULL, &bad) && bad == 0);
    assertf(hts_profile_words_safe(0, NULL, NULL));
  }
  {
    static const char *const sitemap[] = {"--sitemap-url", "http://e/"};
    static const char *const sitemap_file[] = {"--sitemap-url", "file:///x"};
    static const char *const sitemap_dash[] = {"--sitemap-url", "-x.com/s"};
    static const char *const clean[] = {"-F", "--CLEAN"};
    static const char *const selftest[] = {"-F", "-#test=x"};
    static const char *const warc[] = {"--warc-file", "a.warc"};
    /* each has a separator or a drive colon */
    static const char *const warc_out[] = {"a/b", "a\\b",     "c:b",
                                           "/b",  "\\\\h\\s", "a/../../b"};
    size_t k;

    assertf(hts_profile_words_safe(2, sitemap, NULL));
    assertf(!hts_profile_words_safe(2, sitemap_file, NULL));
    assertf(!hts_profile_words_safe(2, sitemap_dash, NULL));
    assertf(!hts_profile_words_safe(2, clean, NULL));
    assertf(!hts_profile_words_safe(2, selftest, NULL));
    assertf(hts_profile_words_safe(2, warc, NULL));
    for (k = 0; k < sizeof(warc_out) / sizeof(warc_out[0]); k++) {
      const char *const out[] = {"--warc-file", warc_out[k]};

      assertf(!hts_profile_words_safe(2, out, NULL));
    }
    /* the converter drops a name the engine would refuse (1024 bytes) */
    for (k = 1023; k <= 1024; k++) {
      String ini = STRING_EMPTY;
      char **words;
      int n = 0, w;
      hts_boolean sent = HTS_FALSE;

      StringCat(ini, "Warc=1\nWarcFile=");
      while (StringLength(ini) < k + 16)
        StringAddchar(ini, 'a');
      StringCat(ini, "\n");
      words = hts_winprofile_argv(StringBuff(ini), StringLength(ini), &n);
      assertf(words != NULL);
      for (w = 0; w < n; w++)
        sent = sent || strcmp(words[w], "--warc-file") == 0;
      assertf(sent == (k < 1024));
      hts_winprofile_argv_free(words);
      StringFree(ini);
    }
  }
  for (i = 0; i < sizeof(amp) / sizeof(amp[0]); i++) {
    String text = STRING_EMPTY;

    if (hts_profile_words_safe(1, &amp[i], NULL)) {
      fprintf(stderr, "winprofile-hostile: %s was allowed\n", amp[i]);
      return 1;
    }
    StringSprintf(text, "WildCardFilters=+a %s\n", amp[i]);
    words = hts_winprofile_argv(StringBuff(text), StringLength(text), &n);
    if (words == NULL || !wp_has(words, "+a") || wp_has(words, amp[i])) {
      fprintf(stderr, "winprofile-hostile: %s was not dropped\n", amp[i]);
      return 1;
    }
    for (k = 0; k < (size_t) n; k++)
      if (strncmp(words[k], "-%", 2) == 0 &&
          strcmp(words[k] + 2, amp[i] + 2) == 0) {
        fprintf(stderr, "winprofile-hostile: %s was sent\n", words[k]);
        return 1;
      }
    hts_winprofile_argv_free(words);
    StringFree(text);
  }
  {
    static const char *const exec[] = {"+a", "-&c1.0V", "/x/evil.sh"};
    static const char *const none[] = {"+a", "(none)"};
    static const char *const kept[] = {"+a", "-&x/y"};

    assertf(!hts_profile_words_safe(3, exec, NULL));
    assertf(!hts_profile_words_safe(2, none, NULL));
    assertf(hts_profile_words_safe(2, kept, NULL));
  }
  for (i = 0; i < sizeof(local) / sizeof(local[0]); i++) {
    String text = STRING_EMPTY;
    size_t j;

    if (hts_profile_words_safe(1, &local[i], NULL)) {
      fprintf(stderr, "winprofile-hostile: %s was allowed\n", local[i]);
      return 1;
    }
    /* the same word typed in the filter field, '%' escaped as the file does */
    StringCat(text, "WildCardFilters=+a ");
    for (j = 0; local[i][j] != '\0'; j++) {
      if (local[i][j] == '%')
        StringAddchar(text, '%');
      StringAddchar(text, local[i][j]);
    }
    StringCat(text, " -*.gif\n");
    words = hts_winprofile_argv(StringBuff(text), StringLength(text), &n);
    assertf(words != NULL);
    if (!wp_has(words, "+a") || !wp_has(words, "-*.gif") ||
        wp_has(words, local[i])) {
      fprintf(stderr, "winprofile-hostile: %s was not dropped\n", local[i]);
      return 1;
    }
    hts_winprofile_argv_free(words);
    StringFree(text);
  }
  printf("winprofile-hostile self-test OK, %u cases, %u glued, %u local, "
         "%u amp, %u address, %u refused\n",
         (unsigned) (sizeof(cases) / sizeof(cases[0])), sweep,
         (unsigned) (sizeof(local) / sizeof(local[0])),
         (unsigned) (sizeof(amp) / sizeof(amp[0])),
         (unsigned) (sizeof(address) / sizeof(address[0])),
         (unsigned) (sizeof(refused) / sizeof(refused[0])));
  return 0;
}

/* ------------------------------------------------------------ */
/* Registry: this module's tests, in the order -#test lists them. */
/* ------------------------------------------------------------ */

const struct selftest_entry selftests_winprofile[] = {
    {"winprofile-argv", "",
     "hts_winprofile_argv() against WinHTTrack's mapping and the key table",
     st_winprofile_argv},
    {"winprofile-hostile", "",
     "hts_winprofile_argv() on malformed and oversized profiles",
     st_winprofile_hostile},
    {NULL, NULL, NULL, NULL},
};
