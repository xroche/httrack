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
    "KeepDoubleSlashes=1\r\nPause=9\r\n";

/* What lance() builds from wp_full, one compacted flag per word. MailIndex
   sends nothing, because WinHTTrack's -%M is MHT output to the engine. */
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
    "--sitemap-url",
    "http://e/sitemap.xml",
    "--single-file",
    "--single-file-max-size",
    "1000",
    "--changes",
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

/* winprofile-argv: the full and the empty profile against WinHTTrack's
   mapping, and every WinHTTrack setting row of the table read, and WarcFile. */
static int st_winprofile_argv(httrackp *opt, int argc, char **argv) {
  hts_boolean used[WINPROFILE_KEY_COUNT];
  char **words;
  int n = -1, rows = 0, i, fail;

  memset(used, 0, sizeof(used));
  words = hts_winprofile_argv_used(wp_full, sizeof(wp_full) - 1, &n, used);
  fail = wp_expect("full", words, wp_full_argv);
  assertf(fail || n == (int) (sizeof(wp_full_argv) / sizeof(char *)) - 1);
  hts_winprofile_argv_free(words);
  for (i = 0; i < WINPROFILE_KEY_COUNT; i++) {
    const winprofile_key_t *const r = &winprofile_keys[i];
    const hts_boolean want =
        (wp_owned_by(r->owners, "win") && strcmp(r->scope, "setting") == 0) ||
        strcmp(r->key, "WarcFile") == 0;

    if (used[i] != want) {
      fprintf(stderr, "row %s: %s\n", r->key,
              want ? "a WinHTTrack setting nothing reads"
                   : "read, but no WinHTTrack setting");
      fail = 1;
    }
    rows += used[i] ? 1 : 0;
  }
  words = hts_winprofile_argv("", 0, NULL);
  fail |= wp_expect("empty", words, wp_empty_argv);
  hts_winprofile_argv_free(words);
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
    const char *hasnt[2]; /* words that must be absent */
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
      /* -F takes a value starting with '-', not an option's name */
      {"UserID=-O/etc\n", {"-F", "-O/etc"}, {NULL}},
      {"UserID=-r1\n", {"-F", "-r1"}, {NULL}},
      {"UserID=-q\n", {NULL}, {"-F"}},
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
      {"Build=14\nBuildString=-%h\n", {NULL}, {"-N"}},
      {"Proxy=p\nPort=1\nProxyType=9\n", {"-P", "p:1"}, {NULL}},
      {"Proxy=a -O /x\nPort=1\n", {NULL}, {"-P"}},
      {"Proxy=p\nPort=1 -O /x\n", {NULL}, {"-P"}},
      {"MaxOther=1 -O/x\n", {NULL}, {"-m1 -O/x,0"}},
      {"MaxHtml=1\n", {"-m0,1"}, {NULL}},
      {"Depth=99999999999999999999\n", {NULL}, {"-r99999999999999999999"}},
      {"Depth=3 -O /tmp\n", {NULL}, {"-r3 -O /tmp"}},
      {"ParseAll=\n", {"--extended-parsing"}, {NULL}},
      {"OtherHeaders=%0a%0a  %0a\n", {NULL}, {"-%X"}},
      {"OtherHeaders=X-A: 1%0dEvil: 2\n", {NULL}, {"-%X"}},
      {"CookiesFile=/tmp/c.txt\n", {NULL}, {"--cookies-file"}},
      {"WildCardFilters=+*.png --quiet www.x.com/ -*.gif\n",
       {"+*.png", "www.x.com/", "-*.gif"},
       {"--quiet"}},
      {"WildCardFilters=+a -V touch$IFS/tmp/PWNED -*.gif\n",
       {"+a", "-*.gif"},
       {"-V", "touch$IFS/tmp/PWNED"}},
      {"WildCardFilters=+a -O /x -*.gif\n", {"+a", "-*.gif"}, {"-O", "/x"}},
      {"WildCardFilters=+a -qO /x\n", {"+a"}, {"-qO", "/x"}},
      {"WildCardFilters=+a --bundle-dir /x\n", {"+a"}, {"--bundle-dir", "/x"}},
      {"WildCardFilters=-%%U +a\n", {"+a"}, {"-%U"}},
      {"WildCardFilters=-%%W /x.so:f +a\n", {"+a"}, {"-%W", "/x.so:f"}},
      {"WildCardFilters=-r9 x\n", {"x"}, {"-r9"}},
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
      {"MaxRetryAfter=3601\n", {"--max-retry-after", "3600"}, {NULL}},
      {"MaxRetryAfter=99999999999999999999\n", {NULL}, {"--max-retry-after"}},
      {"MaxRetryAfter=3600\n", {"--max-retry-after", "3600"}, {NULL}},
      {"HostAlias=bad rule\n", {NULL}, {"--host-alias"}},
      {"Wacz=1\n", {"--wacz"}, {"--warc"}},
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
      {"MIMEDefsExt1= php\nMIMEDefsMime1=text/html \n",
       {"--assume", "php=text/html"},
       {NULL}},
      {"MIMEDefsExt1=php\n", {NULL}, {"--assume"}},
      {"MIMEDefsExt1=php\nMIMEDefsMime1= \n", {NULL}, {"--assume"}},
      {"MIMEDefsMime1=text/html\n", {NULL}, {"--assume"}},
      {"MIMEDefsExt2=php\nMIMEDefsMime2=text/html\n",
       {"--assume", "php=text/html"},
       {NULL}},
      /* an older spelling stands in for a missing key, validated alike */
      {"Pause=1:3\n", {"--pause", "1:3"}, {NULL}},
      {"Pause=abc\n", {NULL}, {"--pause"}},
      {"PauseFiles=2\nPause=1:3\n", {"--pause", "2"}, {"1:3"}},
      {"ProxyProtocol=1\nProxy=p.example\nPort=1080\n",
       {"-P", "socks5://p.example:1080"},
       {NULL}},
      {"ProxyType=0\nProxyProtocol=1\nProxy=p\nPort=1\n",
       {"-P", "p:1"},
       {NULL}},
      {"KeepWwwPrefix=1\n", {"--keep-www-prefix"}, {NULL}},
      {"KeepWww=0\nKeepWwwPrefix=1\n", {NULL}, {"--keep-www-prefix"}},
      {"KeepDoubleSlashes=1\n", {"--keep-double-slashes"}, {NULL}},
      {"Iso9660=1\n", {"-L2"}, {NULL}},
      {"Dos=0\nIso9660=1\n", {"-L2"}, {NULL}},
      {"Dos=1\nIso9660=1\n", {"-L0"}, {"-L2"}},
      {"Iso9660=0\n", {NULL}, {"-L2"}},
      /* only a bare file name, which lands in the mirror's folder */
      {"Warc=1\nWarcFile= my-1_A.warc \n",
       {"--warc", "--warc-file", "my-1_A.warc"},
       {NULL}},
      {"WarcFile=x\n", {NULL}, {"--warc-file"}},
      {"SitemapUrl=http://e/\n", {NULL}, {"--sitemap-url"}},
      {"Sitemap=1\nSitemapUrl=-x\n", {"--sitemap"}, {"--sitemap-url"}},
      {"AcceptDefault=image=x/y\n", {NULL}, {"--accept"}},
      {"Charset=utf-8\nUserID=\xc3\xa9t\xc3\xa9\xff\n",
       {"-F", "\xc3\xa9t\xc3\xa9\xff"},
       {NULL}},
      {"PauseFiles=abc\n", {NULL}, {"--pause"}},
      /* saturates as sscanf("%d") does, where a wrap would read 0 */
      {"Near=4294967296\n", {"--near"}, {NULL}},
      {"Near=-4294967296\n", {"--near"}, {NULL}},
      {"MaxConn=0.25\n", {"-%c0.25"}, {NULL}},
      {"MaxConn=1.1234567\n", {"-%c1.1234567"}, {NULL}},
      {"MaxConn=0.1234567890123456\n", {"-%c0.1234567890123456"}, {NULL}},
      /* an option's number goes with it, not as a URL */
      {"WildCardFilters=+a -c 8 -*.gif\n", {"+a", "-*.gif"}, {"8"}},
      {"WildCardFilters=+a 8\n", {"+a", "8"}, {NULL}},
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
      /* an address is judged as the engine decodes it ("%%" is one '%') */
      {"WildCardFilters=+a %%66ile:///etc/hostname\n",
       {"+a"},
       {"%66ile:///etc/hostname"}},
      {"WildCardFilters=+a fil%%65:///etc/hostname\n",
       {"+a"},
       {"fil%65:///etc/hostname"}},
      {"WildCardFilters=+a %%46ILE:///etc/hostname\n",
       {"+a"},
       {"%46ILE:///etc/hostname"}},
      {"WildCardFilters=+a %%20file:///etc/hostname\n",
       {"+a"},
       {"%20file:///etc/hostname"}},
      {"WildCardFilters=+a %%20@/etc/passwd\n", {"+a"}, {"%20@/etc/passwd"}},
      {"WildCardFilters=+a %%77ww.x.com/\n", {"+a", "%77ww.x.com/"}, {NULL}},
      /* "?>post" sends a local file, or a body, as the request */
      {"WildCardFilters=+a http://e/?>postfile:/etc/hostname\n",
       {"+a"},
       {"http://e/?>postfile:/etc/hostname"}},
      {"WildCardFilters=+a http://e/?>%%70ostfile:/etc/hostname\n",
       {"+a"},
       {"http://e/?>%70ostfile:/etc/hostname"}},
      {"WildCardFilters=+a http://e/?>post:a=1\n",
       {"+a"},
       {"http://e/?>post:a=1"}},
      {"WildCardFilters=http://e/?%%3Epostfile:x\n",
       {"http://e/?%3Epostfile:x"},
       {NULL}},
      {"Sitemap=1\nSitemapUrl=file:///etc/x\n",
       {"--sitemap"},
       {"--sitemap-url"}},
      {"WildCardFilters=www.x.com/p HTTPS://b/ ftp://c/\n",
       {"www.x.com/p", "HTTPS://b/", "ftp://c/"},
       {NULL}},
  };

  /* Each must give the empty profile's words: the value is no number. */
  static const char *const not_numbers[] = {
      "MaxConn=1.5e",     "MaxConn=5.",
      "MaxConn=.5",       "MaxConn=1.12345678901234567",
      "Depth=2147483647", "Depth=-1",
      "Depth=+1",         "Depth=0x5",
      "MaxOther=1,2",     "Sockets=4 #P",
      "Depth=1%%H",       "Retry=2 -#Z",
  };
  static const char *const glued[] = {
      "Depth",    "ExtDepth", "MaxAll",  "MaxWait", "MaxHtml",
      "MaxOther", "Sockets",  "TimeOut", "RateOut", "Retry",
      "MaxTime",  "MaxRate",  "MaxConn", "MaxLinks"};
  /* hts_winprofile_allowed() refuses each alone. */
  static const char *const refused[] = {"-r5#R",
                                        "-r05",
                                        "-r",
                                        "-c4#P",
                                        "-m5,0#R",
                                        "-m05,0",
                                        "-m5",
                                        "-%c0.5e",
                                        "--quiet",
                                        "-O",
                                        "+",
                                        "-F",
                                        "-#Z",
                                        "file:///etc/hostname",
                                        "@/etc/passwd",
                                        "%66ile:///etc/hostname",
                                        "%20@list",
                                        "-&c0.5V",
                                        "http://e/?>%70ostfile:/x"};
  static const char *const no_value[] = {"-F", "-O"};
  static const char *const local_sitemap[] = {"--sitemap-url", "file:///x"};
  /* Each must give no --warc-file, and be refused after it. */
  static const char *const warc_bad[] = {"../x", "/tmp/x", "a/b", "a\\b",
                                         "C:x",  ".x",     "-x",  "a..b",
                                         "a b",  "x%09y"};
  /* each option taking the next word, as its "%%" escape in the file */
  static const char *const dash_amp[] = {"V",   "O",   "F",   "P",   "N",
                                         "%%W", "%%L", "%%S", "%%K", "%%X",
                                         "%%F", "%%A", "%%R", "%%C", "%%b"};
  unsigned sweep = 0, amp = 0;

  char *big;
  char **words;
  size_t i, k;
  int n = -1;

  assertf(hts_winprofile_argv(NULL, 0, &n) == NULL && n == -1);
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const char *const *has = cases[i].has;

    words = hts_winprofile_argv(cases[i].text, strlen(cases[i].text), NULL);
    assertf(words != NULL);
    for (k = 0; k < 3 && has[k] != NULL; k++)
      ;
    if ((k != 0 && !wp_holds(words, has, k)) ||
        (cases[i].hasnt[0] != NULL && wp_has(words, cases[i].hasnt[0])) ||
        (cases[i].hasnt[1] != NULL && wp_has(words, cases[i].hasnt[1]))) {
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
  /* Past 31999 bytes a line is cut and its tail is no key, the next line is
     read, and a value past the engine's cap is dropped. */
  big = (char *) malloct(70000);
  assertf(big != NULL);
  memset(big, 'a', 70000);
  memcpy(big, "UserID=", 7);
  memcpy(big + 35000, "\rTest=1", 7);
  memcpy(big + 40000, "\nNear=1\n", 8);
  words = hts_winprofile_argv(big, 70000, NULL);
  assertf(words != NULL);
  assertf(!wp_has(words, "-F") && !wp_has(words, "--test") &&
          wp_has(words, "--near"));
  hts_winprofile_argv_free(words);
  /* A line keeps exactly 31999 bytes: "+keep9" ends on the last one. */
  memset(big, ' ', 32100);
  memcpy(big, "WildCardFilters=", 16);
  memcpy(big + 31999 - 6, "+keep9", 6);
  memcpy(big + 32000, "+lost\n", 6);
  words = hts_winprofile_argv(big, 32100, NULL);
  assertf(words != NULL);
  assertf(wp_has(words, "+keep9") && !wp_has(words, "+lost"));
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
  /* A filter word is judged as the command line rewrites it: "-&c0.5V" is
     read as "-%c0.5V", a rate then -V taking the next word. */
  for (i = 0; i < sizeof(dash_amp) / sizeof(dash_amp[0]); i++) {
    static const char *const shapes[] = {"0.5", "."};
    String text = STRING_EMPTY;
    int c, m;

    for (m = 0; m < 2; m++)
      for (c = '#'; c <= 'z'; c++) {
        if (c != '#' && c != '%' && !hts_isalpha((unsigned char) c))
          continue;
        char one[3] = {(char) c, '\0', '\0'};

        /* "%%" is the file's escape for one '%' */
        if (c == '%')
          one[1] = '%';
        StringClear(text);
        StringCat(text, "WildCardFilters=+a -&");
        StringCat(text, one);
        StringCat(text, shapes[m]);
        StringCat(text, dash_amp[i]);
        StringCat(text, " payload -*.gif");
        words = hts_winprofile_argv(StringBuff(text), StringLength(text), NULL);
        assertf(words != NULL);
        /* payload may stay as an address, never as an option's value */
        for (k = 0; words[k] != NULL; k++)
          if ((k > 0 && strcmp(words[k], "payload") == 0 &&
               hts_rule_would_be_read_as_opt(words[k - 1])) ||
              strncmp(words[k], "-&", 2) == 0) {
            fprintf(stderr, "winprofile-hostile: %s kept %s\n",
                    StringBuff(text), words[k]);
            return 1;
          }
        hts_winprofile_argv_free(words);
        amp++;
      }
    StringFree(text);
  }
  assertf(hts_winprofile_allowed(wp_full_argv,
                                 sizeof(wp_full_argv) / sizeof(char *) - 1));
  assertf(hts_winprofile_allowed(wp_empty_argv,
                                 sizeof(wp_empty_argv) / sizeof(char *) - 1));
  for (i = 0; i < sizeof(refused) / sizeof(refused[0]); i++)
    if (hts_winprofile_allowed(&refused[i], 1)) {
      fprintf(stderr, "winprofile-hostile: %s was allowed\n", refused[i]);
      return 1;
    }
  assertf(!hts_winprofile_allowed(no_value, 2));
  assertf(!hts_winprofile_allowed(local_sitemap, 2));
  for (i = 0; i < sizeof(warc_bad) / sizeof(warc_bad[0]) + 2; i++) {
    String text = STRING_EMPTY;
    const char *pair[2] = {"--warc-file", NULL};
    const size_t len = i < sizeof(warc_bad) / sizeof(warc_bad[0]) ? 0
                       : i % 2 == 0                               ? 128
                                                                  : 129;
    const hts_boolean ok = len == 128;

    StringCat(text, "Warc=1\nWarcFile=");
    if (len == 0)
      StringCat(text, warc_bad[i]);
    else
      for (k = 0; k < len; k++)
        StringAddchar(text, 'w');
    words = hts_winprofile_argv(StringBuff(text), StringLength(text), NULL);
    assertf(words != NULL && words[0] != NULL);
    pair[1] = StringBuff(text) + strlen("Warc=1\nWarcFile=");
    if (wp_has(words, "--warc-file") != ok ||
        hts_winprofile_allowed(pair, 2) != ok) {
      fprintf(stderr, "winprofile-hostile: WarcFile=%s\n", pair[1]);
      return 1;
    }
    hts_winprofile_argv_free(words);
    StringFree(text);
  }
  printf("winprofile-hostile self-test OK, %u cases, %u glued, %u -&\n",
         (unsigned) (sizeof(cases) / sizeof(cases[0])), sweep, amp);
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
