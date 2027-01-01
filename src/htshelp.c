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
/*       command-line help system                               */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htshelp.h"

/* specific definitions */
#include "htsbase.h"
#include "htscoremain.h"
#include "htscatchurl.h"
#include "htslib.h"
#include "htslines.h"
#include "htsio.h"
#include "htstools.h"
#include "htsalias.h"
#include "htsmodules.h"
#ifdef _WIN32
#else
#ifdef HAVE_UNISTD_H
#include <unistd.h>
#endif
#endif
/* END specific definitions */

static int help_query(const char *list, int def);

/* configure names the host triplet; MSVC has no config.h to carry one. */
#ifndef HTS_PLATFORM_NAME
#if defined(_M_ARM64)
#define HTS_PLATFORM_NAME "windows-arm64"
#elif defined(_M_AMD64)
#define HTS_PLATFORM_NAME "windows-x64"
#elif defined(_M_IX86)
#define HTS_PLATFORM_NAME "windows-x86"
#else
#define HTS_PLATFORM_NAME "unknown"
#endif
#endif

#ifdef _WIN32
#define HTS_GUI_HINT "run 'WinHTTrack.exe' to get the GUI version."
#else
/* Debian ships webhttrack apart, so do not say "run it". */
#define HTS_GUI_HINT "the GUI version is 'webhttrack'."
#endif

static void infomsg(const char *msg) {
  int done = 0;

  if (msg == NULL)
    return;

  /* show the long-option alias? */
  if (((int) strlen(msg)) > 4 && msg[0] == ' ' && msg[2] != ' ' &&
      (msg[3] == ' ' || msg[4] == ' ')) {
    char cmd[32] = "-";
    int p;

    sscanf(msg, "%30s", cmd + strlen(cmd));
    /* try the flag as-is, then strip a trailing N as the numeric-arg
       placeholder (cN -> c); this order keeps -%N from becoming -% */
    p = optreal_find(cmd);
    if (p < 0 && (int) strlen(cmd) > 2 && hts_lastchar(cmd) == 'N') {
      hts_striplastchar(cmd, 'N');
      p = optreal_find(cmd);
    }
    if (p >= 0) {
      /* type of parameter: number, param, param concatenated, single cmd */
      const hts_optclass cls = hts_optalias[p].cls;

      if (cls == HTS_OPT_PARAM || cls == HTS_OPT_PARAMN || cls == HTS_OPT_LEVEL)
        printf("%s (--%s[=N])\n", msg, optalias_value(p));
      else if (cls == HTS_OPT_ONOFF)
        printf("%s (--%s[=0])\n", msg, optalias_value(p));
      else if (cls == HTS_OPT_PARAM1)
        printf("%s (--%s <param>)\n", msg, optalias_value(p));
      else if (cls == HTS_OPT_PARAM0)
        printf("%s (--%s<param>)\n", msg, optalias_value(p));
      else
        printf("%s (--%s)\n", msg, optalias_value(p));
      done = 1;
    }
  }

  if (!done)
    printf("%s\n", msg);
}

typedef struct help_wizard_buffers {
  char urls[HTS_URLMAXSIZE * 2];
  char mainpath[256];
  char projname[256];
  char stropt[2048];        // options
  char stropt2[2048];       // options longues
  char strwild[2048];       // wildcards
  /* holds all four of the above plus separators: at 4096 a long answer set
     clipped the filters off the command line */
  char cmd[HTS_URLMAXSIZE * 2 + 3 * 2048 + 4];
  char str[256];
  char *argv[256];
} help_wizard_buffers;

void help_wizard(httrackp * opt) {
  help_wizard_buffers *buffers = malloct(sizeof(help_wizard_buffers));

#undef urls
#undef mainpath
#undef projname
#undef stropt
#undef stropt2
#undef strwild
#undef cmd
#undef str
#undef argv

#define urls (buffers->urls)
#define mainpath (buffers->mainpath)
#define projname (buffers->projname)
#define stropt (buffers->stropt)
#define stropt2 (buffers->stropt2)
#define strwild (buffers->strwild)
#define cmd (buffers->cmd)
#define str (buffers->str)
#define argv (buffers->argv)

  //
  char *a;

  //
  if (buffers == NULL) {
    fprintf(stderr, "* memory exhausted in %s, line %d\n", __FILE__, __LINE__);
    return;
  }
  urls[0] = mainpath[0] = projname[0] = stropt[0] = stropt2[0] = strwild[0] =
    cmd[0] = str[0] = '\0';
  //
  strcpybuff(stropt, "-");
  mainpath[0] = projname[0] = stropt2[0] = strwild[0] = '\0';
  //

  printf("\n");
  printf("Welcome to HTTrack Website Copier (Offline Browser) " HTTRACK_VERSION
         "%s\n", hts_get_version_info(opt));
  printf("Copyright (C) 1998-%s Xavier Roche and other contributors\n",
         &__DATE__[7]);
  printf("Note: You are running the commandline version,\n");
  printf("%s\n", HTS_GUI_HINT);
  printf("[compiled: " HTS_PLATFORM_NAME " - MT]\n");
  printf("To see the option list, enter a blank line or try httrack --help\n");
  //
  // Project name
  while(strnotempty(projname) == 0) {
    printf("\n");
    printf("Enter project name :");
    fflush(stdout);
    linput(stdin, HTS_BUF_N(projname, 250));
    if (strnotempty(projname) == 0) {
      /* linput() reports neither EOF nor error, so the retry loop would spin */
      if (feof(stdin) || ferror(stdin)) {
        printf("\nNo project name given, aborting\n");
        freet(buffers);
        return;
      }
      help("httrack", 1);
    }
  }
  //
  // Path
  if (strnotempty(hts_gethome()))
    printf("\nBase path (return=%s/websites/) :", hts_gethome());
  else
    printf("\nBase path (return=current directory) :");
  linput(stdin, HTS_BUF_N(str, 250));
  if (!strnotempty(str)) {
    strcatbuff(str, hts_gethome());
    strcatbuff(str, "/websites/");
  }
  if (strnotempty(str))
    if ((hts_lastchar(str) != '/') && (hts_lastchar(str) != '\\'))
      strcatbuff(str, "/");
  strcatbuff(stropt2, "-O \"");
  strcatbuff(stropt2, str);
  strcatbuff(stropt2, projname);
  strcatbuff(stropt2, "\" ");
  //
  printf("\n");
  printf("Enter URLs (separated by commas or blank spaces) :");
  fflush(stdout);
  linput(stdin, HTS_BUF_N(urls, 250));
  if (strnotempty(urls)) {
    while((a = strchr(urls, ',')))
      *a = ' ';
    while((a = strchr(urls, '\t')))
      *a = ' ';

    // Action
    printf("\nAction:\n");
    switch (help_query
            ("Mirror Web Site(s)|Mirror Web Site(s) with Wizard|Just Get Files Indicated|Mirror ALL links in URLs (Multiple Mirror)|Test Links In URLs (Bookmark Test)|Update/Continue a Mirror",
             1)) {
    case 1:
      break;
    case 2:
      strcatbuff(stropt, "W");
      break;
    case 3:
      strcatbuff(stropt2, "--get ");
      break;
    case 4:
      strcatbuff(stropt2, "--mirrorlinks ");
      break;
    case 5:
      strcatbuff(stropt2, "--testlinks ");
      break;
    case 6:
      strcatbuff(stropt2, "--update ");
      break;
    case 0:
      freet(buffers);
      return;
      break;
    }

    // Proxy
    printf("\nProxy (return=none) :");
    linput(stdin, HTS_BUF_N(str, 250));
    if (strnotempty(str)) {
      while((a = strchr(str, ' ')))
        *a = ':';               // port
      if (!strchr(jump_identification_const(str), ':')) {
        char str2[256];

        printf("\nProxy port (return=8080) :");
        linput(stdin, HTS_BUF_N(str2, 250));
        strcatbuff(str, ":");
        if (strnotempty(str2) == 0)
          strcatbuff(str, "8080");
        else
          strcatbuff(str, str2);
      }
      strcatbuff(stropt2, "-P ");
      strcatbuff(stropt2, str);
      strcatbuff(stropt2, " ");
    }
    // Display
    strcatbuff(stropt2, " -%v ");

    // Wildcards
    printf
      ("\nYou can define wildcards, like: -*.gif +www.*.com/*.zip -*img_*.zip\n");
    printf("Wildcards (return=none) :");
    linput(stdin, HTS_BUF_N(strwild, 250));

    // Options
    do {
      printf
        ("\nYou can define additional options, such as recurse level (-r<number>), separated by blank spaces\n");
      printf("To see the option list, type help\n");
      printf("Additional options (return=none) :");
      linput(stdin, HTS_BUF_N(str, 250));
      if (hts_streq_ci(str, "help")) {
        help("httrack", 2);
      } else if (strnotempty(str)) {
        strcatbuff(stropt2, str);
        strcatbuff(stropt2, " ");
      }
    } while (hts_streq_ci(str, "help"));

    {
      int argc = 1;
      int g = 0;
      int i = 0;
      char prog[] = "winhttrack";

      //
      printf("\n");
      if (strlen(stropt) == 1)
        stropt[0] = '\0';       // aucune
      /* the tail is the filter list, and cmd is split into the argv handed to
         hts_main() below: a clipped line would silently widen the crawl */
      if (!sprintfbuff(cmd, "%s %s %s %s", urls, stropt, stropt2, strwild)) {
        printf("* command line too long (%d bytes max)\n",
               (int) sizeof(cmd) - 1);
        freet(buffers);
        return;
      }
      printf("---> Wizard command line: httrack %s\n\n", cmd);
      printf("Ready to launch the mirror? (Y/n) :");
      fflush(stdout);
      linput(stdin, HTS_BUF_N(str, 250));
      if (strnotempty(str)) {
        if (!((str[0] == 'y') || (str[0] == 'Y'))) {
          freet(buffers);
          return;
        }
      }
      printf("\n");

      // couper en morceaux
      argv[0] = prog;
      argv[1] = cmd;
      argc++;
      while(cmd[i]) {
        if (cmd[i] == '\"')
          g = !g;
        if (cmd[i] == ' ') {
          if (!g) {
            if (argc >= (int) (sizeof(argv) / sizeof(argv[0]))) {
              printf("* too many arguments (%d max)\n",
                     (int) (sizeof(argv) / sizeof(argv[0])));
              freet(buffers);
              return;
            }
            cmd[i] = '\0';
            argv[argc++] = cmd + i + 1;
          }
        }
        i++;
      }
      hts_main(argc, argv);
    }
  }

  /* Free buffers */
  freet(buffers);
#undef urls
#undef mainpath
#undef projname
#undef stropt
#undef stropt2
#undef strwild
#undef cmd
#undef str
#undef argv
}

static int help_query(const char *list, int def) {
  char s[256];
  const char *a;
  int opt;
  int n = 1;

  a = list;
  while(strnotempty(a)) {
    const char *b = strchr(a, '|');

    if (b) {
      char str[256];

      str[0] = '\0';
      //
      strncatbuff(str, a, (int) (b - a));
      if (n == def)
        printf("(enter)\t%d\t%s\n", n++, str);
      else
        printf("\t%d\t%s\n", n++, str);
      a = b + 1;
    } else
      a = list + strlen(list);
  }
  printf("\t0\tQuit");
  do {
    printf("\n: ");
    fflush(stdout);
    linput(stdin, HTS_BUF_N(s, 250));
  } while((strnotempty(s) != 0) && (sscanf(s, "%d", &opt) != 1));
  if (strnotempty(s))
    return opt;
  else
    return def;
}

// Capture d'URL
void help_catchurl(const char *dest_path) {
  char BIGSTK adr_prox[HTS_URLMAXSIZE * 2];
  int port_prox;
  T_SOC soc = catch_url_init_std_sized(&port_prox, HTS_SIZED(adr_prox));

  if (soc != INVALID_SOCKET) {
    char BIGSTK url[HTS_URLMAXSIZE * 2];
    char method[CATCH_URL_METHOD_SIZE];
    char BIGSTK data[CATCH_URL_DATA_SIZE];
    catch_url_status status;

    url[0] = method[0] = data[0] = '\0';
    //
    printf
      ("Okay, temporary proxy installed.\nSet your browser's preferences to:\n\n");
    printf("\tProxy's address: \t%s\n\tProxy's port: \t%d\n", adr_prox,
           port_prox);
    //
    status =
        catch_url_capture(soc, HTS_BUF(url), HTS_BUF(method), HTS_BUF(data));
    if (status == CATCH_URL_OK) {
      char BIGSTK dest[HTS_URLMAXSIZE * 2];
      int i = 0;

      FILE *fp;

      /* owner-only, as it holds the browser's cookies and form fields; a
         dangling link counts as taken */
      for (;;) {
        snprintf(dest, sizeof(dest), "%s%s%d", dest_path, "hts-post", i);
        i++;
        if (fexist_utf8(dest))
          continue;
        fp = hts_fopen_private_new(dest, "wb");
        if (fp != NULL || errno != EEXIST)
          break;
      }
      if (fp != NULL) {
        (void) hts_fwrite_exact(data, strlen(data), fp);
        fclose(fp);
      }
      // former URL!
      {
        /* the start URL twice, each byte of url and dest taking at most 4 */
        char BIGSTK finalurl[(sizeof(url) + sizeof(dest)) * 8 + 256];
#ifdef _WIN32
        const catch_url_shell shell = CATCH_URL_SHELL_WINDOWS;
#else
        const catch_url_shell shell = CATCH_URL_SHELL_POSIX;
#endif

        inplace_escape_check_url(dest, sizeof(dest));
        if (catch_url_command(HTS_BUF(finalurl), url, dest, shell))
          printf("%s", finalurl);
        else
          printf("The captured URL is too long to print\n");
      }
    } else
      printf("Unable to analyse the URL: %s\n", catch_url_strerror(status));
    hts_closesocket(soc);
  } else
    printf("Unable to create a temporary proxy (no remaining port)\n");
}

// mini-aide  (h: help)
//           y
void help(const char *app, int more) {
  char info[2048];
  char fields[256];

  infomsg("");
  if (more != 2) {
    snprintf(info, sizeof(info),
            "HTTrack version " HTTRACK_VERSION "%s",
            hts_is_available());
    infomsg(info);
    snprintf(info, sizeof(info),
            "\tusage: %s <URLs> [-option] [+<URL_FILTER>] [-<URL_FILTER>] [+<mime:MIME_FILTER>] [-<mime:MIME_FILTER>]",
            app);
    infomsg(info);
    infomsg("\twith options listed below: (* is the default value)");
    infomsg("");
  }
  infomsg("General options:");
  infomsg
    ("  O  path for mirror/logfiles+cache (-O path_mirror[,path_cache_and_logfiles])");
  infomsg("");
  infomsg("Action options:");
  infomsg("  w *mirror web sites");
  infomsg("  W  mirror web sites, semi-automatic (asks questions)");
  infomsg("  g  just get files (saved in the current directory)");
  infomsg("  i  continue an interrupted mirror using the cache");
  infomsg
    ("  Y   mirror ALL links located in the first level pages (mirror links)");
  infomsg("");
  infomsg("Proxy options:");
  infomsg("  P  proxy use (-P [socks5://|connect://][user:pass@]proxy:port)");
  infomsg(" %f *use proxy for ftp (f0 don't use)");
  infomsg(" %b  use this local hostname to make/send requests (-%b hostname)");
  infomsg("");
  infomsg("Limits options:");
  infomsg("  rN set the mirror depth to N (* r9999)");
  infomsg(" %eN set the external links depth to N (* %e0)");
  infomsg("  mN maximum file length for a non-html file");
  infomsg("  mN,N2 maximum file length for non html (N) and html (N2)");
  infomsg("  MN maximum overall size that can be uploaded/scanned");
  infomsg("  EN maximum mirror time in seconds (60=1 minute, 3600=1 hour)");
  infomsg("  AN maximum transfer rate in bytes/seconds (1000=1KB/s max)");
  infomsg(" %cN maximum number of connections/seconds (*%c5)");
  infomsg(" %G  random pause of MIN[:MAX] seconds between files (e.g. %G5:10)");
  infomsg(" %JN longest Retry-After obeyed, in seconds (*%J60, 0=no wait)");
  infomsg
    ("  GN pause transfer if N bytes reached, and wait until lock file is deleted");
  infomsg("");
  infomsg("Flow control:");
  infomsg("  cN number of multiple connections (*c4)");
  infomsg("  TN timeout, number of seconds after a non-responding link is"
          " shutdown; also bounds host name resolution");
  infomsg(
      "  RN number of retries, in case of timeout or non-fatal errors (*R2)");
  infomsg
    ("  JN traffic jam control, minimum transfert rate (bytes/seconds) tolerated for a link");
  infomsg
    ("  HN host is abandoned if: 0=never, 1=timeout, 2=slow, 3=timeout or slow");
  infomsg("");
  infomsg("Links options:");
  infomsg
    (" %P *extended parsing, attempt to parse all links, even in unknown tags or Javascript (%P0 don't use)");
  infomsg
    ("  n  get non-html files 'near' an html file (ex: an image located outside)");
  infomsg("  t  also test refused URLs, without saving them");
  infomsg
    (" %L <file> add all URL located in this text file (one URL per line)");
  infomsg
    (" %S <file> add all scan rules located in this text file (one scan rule per line)");
  infomsg(" %m  seed the crawl from the site's sitemap (robots.txt Sitemap:, "
          "then /sitemap.xml); --sitemap-url URL names one explicitly. A "
          "sitemap you name, or one the site declares, is fetched even under "
          "robots.txt Disallow; only the guessed /sitemap.xml obeys it. The "
          "URLs found still pass every filter and scope rule");
  infomsg("");
  infomsg("Build options:");
  infomsg("  NN structure type (0 *original structure, 1+: see below)");
  infomsg("     or user defined structure (-N \"%h%p/%n%q.%t\", "
          "--structure or --user-structure)");
  infomsg("     --structure takes one preset or template: -N1L0 clusters more "
          "short options, --structure=1L0 is refused");
  infomsg
    (" %N  delayed type check, don't make any link test but wait for files download to start instead (experimental) (%N0 don't use, %N1 use for unknown extensions, * %N2 always use)");
  infomsg
    (" %D  cached delayed type check, don't wait for remote type during updates, to speedup them (%D0 wait, * %D1 don't wait)");
  infomsg(" %M  generate a RFC MIME-encapsulated full-archive (.mht)");
  infomsg(" %Z  after the mirror, rewrite each saved page with its "
          "stylesheets, scripts, images and fonts inlined as data: URIs, so "
          "any page opens by double-click anywhere (links between pages stay "
          "relative; audio and video stay links); --single-file-max-size N "
          "caps each asset (default 10485760 bytes). %M is the better "
          "container where a Chromium-family browser is a given: one archive, "
          "no base64 tax on text, a shared asset stored once");
  infomsg(" %t  keep the original file extension, don't rewrite it from the "
          "MIME type (%t0 rewrite)");
  infomsg(
      "--clean-urls  save each page as a folder with index.html, and link "
      "to the folder (about/), for a mirror served by a web server. It implies "
      "%D0, so an update waits for each page's reply");
  infomsg
    ("  LN long names (L1 *long names / L0 8-3 conversion / L2 ISO9660 compatible)");
  infomsg
    ("  KN keep original links (e.g. http://www.adr/link) (K0 *relative link, K absolute links, K4 original links, K3 absolute URI links, K5 transparent proxy link)");
  infomsg("  x  replace external html links by error pages");
  infomsg
    (" %x  do not include any password for external password protected websites (%x0 include)");
  infomsg
    (" %q *include query string for local files (useless, for information purpose only) (%q0 don't include)");
  infomsg(" %g  strip query keys for dedup ([host/pattern=]key1,key2,...)");
  infomsg(" %C  fold other hostnames of one site onto it "
          "([scheme://]alias[,...]=[scheme://]host)");
  infomsg("  o *save the server's error pages (404..) (o0 discard them)");
  infomsg("  X *purge old files after update (X0 keep delete)");
  infomsg(" %p  preserve html files 'as is' (identical to '-K4 -%F \"\"')");
  infomsg(" %T  links conversion to UTF-8");
  infomsg("");
  infomsg("Spider options:");
  infomsg("  bN accept cookies in cookies.txt (0=do not accept,* 1=accept)");
  infomsg(" %K  use a Netscape cookies.txt as the jar, rewritten at the end");
  infomsg("     <URL>#httrack-bundle=<name> crawls <URL> with the user agent,");
  infomsg("     headers and cookies of the login bundle <name>.hts, read from "
          "the project folder or from --bundle-dir <dir>");
  infomsg(" %Y  explain which filter rule accepts or rejects a URL, then exit");
  infomsg("  u  check document type if unknown (cgi,asp..) (u0 don't check, * "
          "u1 check but / (saved as index.html), u2 check always (a / named "
          "by its type))");
  infomsg("  j *parse scripts (j0 don't parse, bitmask: |1 parse default, |4 "
          "don't parse .js |8 don't be aggressive)");
  infomsg("  sN follow robots.txt and meta robots tags (0=never,1=sometimes,* "
          "2=always, 3=always (even strict rules)); a link to a new host "
          "waits for its robots.txt, up to one -T per page plus 1s per host, "
          "then is followed anyway; at a low -c, waiting for a socket can "
          "still cost one -T per host");
  infomsg
    (" %h  force HTTP/1.0 requests (reduce update features, only for old servers or proxies)");
  infomsg
    (" %k  use keep-alive if possible, greately reducing latency for small files and test requests (%k0 don't use)");
  infomsg(" %z  do not request compressed content (%z0 request)");
  infomsg
    (" %B  tolerant requests (accept bogus responses on some servers, but not standard!)");
  infomsg(" %s  update hacks: keep a file already on disk when its size "
          "matches, even on a first crawl, and accept some bogus responses");
  infomsg
    (" %u  url hacks: various hacks to limit duplicate URLs (strip //, www.foo.com==foo.com..)");
  infomsg("     opt out of one url-hack part: --keep-www-prefix "
          "(www.foo.com<>foo.com), --keep-double-slashes (//), "
          "--keep-query-order (?b&a)");
  infomsg
    (" %A  assume that a type (cgi,asp..) is always linked with a mime type (-%A php3,cgi=text/html;dat,bin=application/x-zip)");
  infomsg("     shortcut: '--assume standard' is equivalent to -%A "
          HTS_ASSUME_STANDARD);
  infomsg
    ("     can also be used to force a specific file type: --assume foo.cgi=text/html");
  infomsg
    (" @iN internet protocol (0=both ipv6+ipv4, 4=ipv4 only, 6=ipv6 only)");
  infomsg(" @mN carry connections over Multipath TCP where the system offers"
          " it (0=no, 1=yes)");
  infomsg(" @cN verify https certificates and host names against the system "
          "CA store (0=no, 1=yes)");
  infomsg(" @sN confine the crawl to its own folders (0=no, 1=also limit reads"
          " and never run unconfined; default: limit writes where possible)");
  infomsg(" @r  folder --sandbox also lets the crawl read, such as a library "
          "folder outside /usr (--sandbox-read /mnt/lib)");
  infomsg(" %w  disable a specific external mime module (-%w httrack-plugin)");
  infomsg("");
  infomsg("Browser ID:");
  infomsg
    ("  F  user-agent field sent in HTTP headers (-F \"user-agent name\")");
  infomsg(" %R  default referer field sent in HTTP headers");
  infomsg(" %E  from email address sent in HTTP headers");
  snprintf(info, sizeof(info),
           " %%F  footer string in Html code (-%%F \"Mirrored from {url} on "
           "{date}\"; fields %s, or legacy %%s)",
           hts_footer_field_list(HTS_BUF(fields)));
  infomsg(info);
  infomsg(" %l  preferred language (-%l \"fr, en, jp, *\"");
  infomsg(" %a  accepted formats (-%a \"text/html,image/png;q=0.9,*/*;q=0.1\""
          "; repeat as -%a \"KIND=formats\" for one kind of link: document"
          " iframe frame image style script font audio video object embed");
  infomsg(
      " %X  additional HTTP header line (-%X \"X-Magic: 42\"; an Accept"
      " line replaces every computed Accept, per-kind values included;"
      " Content-Length, Transfer-Encoding, Connection, Keep-Alive, TE,"
      " Upgrade and Expect are dropped; the line goes to every host the crawl"
      " touches, other sites and redirect targets included, so put no secret"
      " in it for a multi-host crawl");
  infomsg(" %Q  send the headers a browser -F implies: its Accept values,"
          " header order and Sec-Fetch-*, and client hints over HTTPS (%Q0"
          " don't)");
  infomsg("");
  infomsg("Log, index, cache");
  infomsg("  C  create/use a cache for updates and retries (C0 no cache,C1 "
          "cache is prioritary,C2 test update before; the default is C1, or C2 "
          "when a finished mirror is in the folder)");
  infomsg("  k  store all files in cache (not useful if files on disk)");
  infomsg(" %r  write an ISO-28500 WARC/1.1 archive; --warc-file NAME sets the "
          "output name, --warc-max-size N rotates segments past N bytes, "
          "--warc-cdx also writes a sorted CDXJ index, --wacz packages it all "
          "as a WACZ file");
  infomsg(" %d  write hts-changes.json listing what this crawl left new, "
          "changed, unchanged and gone compared to the previous mirror");
  infomsg(" @M  write hts-manifest.jsonl, one JSON line per fetched file: URL, "
          "local path, status, type, size, SHA-256, title and referrer");
  infomsg(" @E  write hts-events.jsonl, one JSON line per refused URL with the "
          "reason, then a summary of the refusals");
  infomsg(" @P  at the end, report the URLs fetched, failed, queued and "
          "refused, grouped by pattern such as example.com/calendar?day=*, "
          "in hts-log.txt and as a patterns line in hts-events.jsonl. Links "
          "on pages never parsed are not counted");
  infomsg(" @C  read JSON commands (pause, resume, stop, status, add_url, "
          "setfilters, step, breakpoint, clear_breakpoint) from a file "
          "outside the folders the crawl writes. No link deeper in the mirror "
          "may lead to its folder. Each line runs once by its id, and the "
          "answer goes to hts-events.jsonl, so the option turns on --events. "
          "The crawl "
          "starts paused (--control /tmp/agent.jsonl)");
  infomsg(
      " @H  with --control, the hosts that added URLs and rules may reach, "
      "as host or host:port (default: the start hosts, widened by -d, -l or "
      "-e) (--control-hosts example.com,localhost:8080)");
  infomsg(" @IN with --control, stop when paused with no command for N seconds "
          "(0=never, default 600). A run stopped before any file fails");
  infomsg(" @X  exit with a distinct non-zero status when the run did not "
          "complete: 5 capped, 6 interrupted, 7 failed, 8 an output file lost");
  infomsg(" %n  do not re-download locally erased files");
  infomsg
    (" %v  display on screen filenames downloaded (in realtime) - * %v1 short version - %v2 full animation");
  infomsg("  Q  no log - quiet mode");
  infomsg("  q  no questions - quiet mode");
  infomsg("  z  log - extra infos");
  infomsg("  Z  log - debug");
  infomsg("  v  log on screen");
  infomsg("  f  log in files");
  infomsg("  f2 *one single log file");
  infomsg("  I *make an index (I0 don't make)");
  infomsg(" %i  make a top index for a project folder (* %i0 don't make)");
  infomsg(" %I  make a searchable index: %I1 index.txt, %I2 sindex.html (* %I0 "
          "don't make)");
  infomsg("");
  infomsg("Expert options:");
  infomsg("  pN priority mode: (* p3)");
  infomsg("      p0 just scan, don't save anything (for checking links)");
  infomsg("      p1 save only html files");
  infomsg("      p2 save only non html files");
  infomsg("     *p3 save all files");
  infomsg("      p7 get html files before, then treat other files");
  infomsg("  S  stay on the same directory");
  infomsg("  D *can only go down into subdirs");
  infomsg("  U  can only go to upper directories");
  infomsg("  B  can both go up&down into the directory structure");
  infomsg("  a *stay on the same address");
  infomsg("  d  stay on the same principal domain");
  infomsg("  l  stay on the same TLD (eg: .com)");
  infomsg("  e  go everywhere on the web");
  infomsg(" %H  debug HTTP headers in logfile");
  infomsg("");
  infomsg("Guru options: (do NOT use if possible)");
  infomsg(" #test  list engine self-tests (run one with -#test=NAME [args])");
  infomsg(" #C  cache list (-#C '*.com/spider*.gif'");
  infomsg(" #R  cache repair (damaged cache)");
  infomsg(" #d  debug parser");
  infomsg(" #E  extract new.zip cache meta-data in meta.zip");
  infomsg(" #f  always flush log files");
  infomsg(" #FN maximum number of filters");
  infomsg(" #h  version info");
  infomsg(" #K  scan stdin (debug)");
  infomsg(" #L  maximum number of links (-#L1000000)");
  infomsg(" #p  display ugly progress information");
  infomsg(" #P  catch URL");
  infomsg(" #T  generate transfer ops. log every minutes");
  infomsg(" #u  wait time");
  infomsg(" #Z  generate transfer rate statistics every minutes");
  infomsg("");
  infomsg
    ("Dangerous options: (do NOT use unless you exactly know what you are doing)");
  infomsg
    (" %!  bypass built-in security limits aimed to avoid bandwidth abuses (bandwidth, simultaneous connections)");
  infomsg("     IMPORTANT NOTE: DANGEROUS OPTION, ONLY SUITABLE FOR EXPERTS");
  infomsg("                     USE IT WITH EXTREME CARE");
  infomsg("");
  infomsg("Command-line specific options:");
  infomsg
    ("  V execute system command after each files ($0 is the filename: -V \"rm \\$0\")");
  infomsg("     $0 reaches the shell as a parameter, so a command that "
          "evaluates its");
  infomsg("     argument (let, declare -i, eval, test -v, read, printf -v, "
          "trap, sh -c)");
  infomsg("     reads it as code");
  infomsg(" %W use an external library function as a wrapper (-%W "
          "myfoo.so[,myparameters])");
  infomsg("  y  ignored, kept for old scripts (Ctrl-Z always suspends)");
  infomsg("");
  infomsg("Details: Option N");
  infomsg("  N0 Site-structure (default)");
  infomsg("  N1 HTML in web/, images/other files in web/images/");
  infomsg("  N2 HTML in web/HTML, images/other in web/images");
  infomsg("  N3 HTML in web/,  images/other in web/");
  infomsg
    ("  N4 HTML in web/, images/other in web/xxx, where xxx is the file extension (all gif will be placed onto web/gif, for example)");
  infomsg("  N5 Images/other in web/xxx and HTML in web/HTML");
  infomsg("  N99 All files in web/, with random names (gadget !)");
  infomsg("  N100 Site-structure, without www.domain.xxx/");
  infomsg
    ("  N101 Identical to N1 except that \"web\" is replaced by the site's name");
  infomsg
    ("  N102 Identical to N2 except that \"web\" is replaced by the site's name");
  infomsg
    ("  N103 Identical to N3 except that \"web\" is replaced by the site's name");
  infomsg
    ("  N104 Identical to N4 except that \"web\" is replaced by the site's name");
  infomsg
    ("  N105 Identical to N5 except that \"web\" is replaced by the site's name");
  infomsg
    ("  N199 Identical to N99 except that \"web\" is replaced by the site's name");
  infomsg("  N1001 Identical to N1 except that there is no \"web\" directory");
  infomsg("  N1002 Identical to N2 except that there is no \"web\" directory");
  infomsg
    ("  N1003 Identical to N3 except that there is no \"web\" directory (option set for g option)");
  infomsg("  N1004 Identical to N4 except that there is no \"web\" directory");
  infomsg("  N1005 Identical to N5 except that there is no \"web\" directory");
  infomsg("  N1099 Identical to N99 except that there is no \"web\" directory");
  infomsg("Details: User-defined option N");
  infomsg("  '%n' Name of file without file type (ex: image)");
  infomsg("  '%N' Name of file, including file type (ex: image.gif)");
  infomsg("  '%t' File type (ex: gif)");
  infomsg("  '%p' Path [without ending /] (ex: /someimages)");
  infomsg("  '%h' Host name (ex: www.example.com)");
  infomsg("  '%M' URL MD5 (128 bits, 32 ascii bytes)");
  infomsg("  '%Q' query string MD5 (128 bits, 32 ascii bytes)");
  infomsg("  '%k' full query string");
  infomsg("  '%r' protocol name (ex: http)");
  infomsg("  '%q' small query string MD5 (16 bits, 4 ascii bytes)");
  infomsg("     '%s?' Short name version (ex: %sN)");
  infomsg("  '%[param]' param variable in query string");
  infomsg
    ("  '%[param:before:after:empty:notfound]' advanced variable extraction");
  infomsg("Details: User-defined option N and advanced variable extraction");
  infomsg("   %[param:before:after:empty:notfound]");
  infomsg("   param : parameter name");
  infomsg("   before : string to prepend if the parameter was found");
  infomsg("   after : string to append if the parameter was found");
  infomsg
    ("   notfound : string replacement if the parameter could not be found");
  infomsg("   empty : string replacement if the parameter was empty");
  infomsg
    ("   all fields, except the first one (the parameter name), can be empty");
  infomsg("");
  infomsg("Details: Option K");
  infomsg("  K0  foo.cgi?q=45  ->  foo4B54.html?q=45 (relative URI, default)");
  infomsg("  K                 ->  http://www.example.com/folder/foo.cgi?q=45 "
          "(absolute URL)");
  infomsg("  K3                ->  /folder/foo.cgi?q=45 (absolute URI)");
  infomsg("  K4                ->  foo.cgi?q=45 (original URL)");
  infomsg(
      "  K5                ->  http://www.example.com/folder/foo4B54.html?q=45 "
      "(transparent proxy URL)");
  infomsg("");
  infomsg("Shortcuts:");
  infomsg("--mirror      <URLs> *make a mirror of site(s) (default)");
  infomsg
    ("--get         <URLs>  get the files indicated, do not seek other URLs (-qg)");
  infomsg("--list   <text file>  add all URL located in this text file (-%L)");
  infomsg("--mirrorlinks <URLs>  mirror all links in 1st level pages (-Y)");
  infomsg("--testlinks   <URLs>  test links in pages (-r1p0C0I0t)");
  infomsg
    ("--spider      <URLs>  spider site(s), to test links: reports Errors & Warnings (-p0C0I0t)");
  infomsg("--testsite    <URLs>  identical to --spider");
  infomsg
    ("--skeleton    <URLs>  make a mirror, but gets only html files (-p1)");
  infomsg("--update              update a mirror, without confirmation (-iC2)");
  infomsg
    ("--continue            continue a mirror, without confirmation (-iC1)");
  infomsg("");
  infomsg
    ("--catchurl            create a temporary proxy to capture an URL or a form post URL");
  infomsg("--clean               erase cache & log files");
  infomsg("--allow-root          run as root, which is refused otherwise");
  infomsg("");
  infomsg("--http10              force http/1.0 requests (-%h)");
  infomsg("");
  infomsg("Details: Option %W: External callbacks prototypes");
  infomsg("see htsdefines.h");
  infomsg("");
  infomsg("example: httrack www.example.com/bob/");
  infomsg("means:   mirror site www.example.com/bob/ and only this site");
  infomsg("");
  infomsg("example: httrack www.example.com/bob/ other.example.com/mike/ "
          "+*.com/*.jpg -mime:application/*");
  infomsg
    ("means:   mirror the two sites together (with shared links) and accept any .jpg files on .com sites");
  infomsg("");
  infomsg("example: httrack www.example.com/bob/bobby.html +* -r6");
  infomsg
    ("means get all files starting from bobby.html, with 6 link-depth, and possibility of going everywhere on the web");
  infomsg("");
  infomsg("example: httrack www.example.com/bob/bobby.html --spider -P "
          "proxy.example.com:8080");
  infomsg("runs the spider on www.example.com/bob/bobby.html using a proxy");
  infomsg("");
  infomsg("example: httrack --update");
  infomsg("updates a mirror in the current folder");
  infomsg("");
  infomsg("example: httrack");
  infomsg("will bring you to the interactive mode");
  infomsg("");
  infomsg("example: httrack --continue");
  infomsg("continues a mirror in the current folder");
  infomsg("");
  snprintf(info, sizeof(info), "HTTrack version " HTTRACK_VERSION "%s",
          hts_is_available());
  infomsg(info);
  snprintf(info, sizeof(info),
           "Copyright (C) 1998-%s Xavier Roche and other contributors",
           &__DATE__[7]);
  infomsg(info);
  infomsg("[compiled: " HTS_PLATFORM_NAME "]");
  infomsg("Note: " HTS_GUI_HINT);
  infomsg(NULL);
}
