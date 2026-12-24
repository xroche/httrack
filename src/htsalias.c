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
/* File: htsalias.c subroutines:                                */
/*       alias for command-line options and config files        */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsbase.h"
#include "htsalias.h"
#include "htscmdline.h"
#include "htsglobal.h"
#include "htslib.h"
#include "htslines.h"

#include <errno.h>
#include <float.h>
#include <limits.h>
#include <stdint.h>

/*
  Aliases for command-line and config file definitions
  These definitions can be used:
  in command line:
  --sockets=8       --cache=0
  --sockets 8       --cache off
                    --nocache
  -c8               -C0
  --wide-mirror     --tiny-mirror     (--mirror at --wide/--tiny's count)
  in config file:
  sockets=8         cache=0
  set sockets 8     cache off

*/
/* clang-format off: hand-aligned table; clang-format reflows the whole
   initializer (2->4 space) and the class list on any edit. */
/* clang-format off */
/*
  single : no options, and a value (--index=0, --noindex) is refused
  onoff  : optional 0/1 value, whose short form takes a 0 suffix (-I0)
  level  : optional numeric value, which the short form parses (-%v2)
  param  : this option takes a number (1, for example); the short form clusters (-R1C1c8), but a long value it cannot read whole is refused
  param1 : this option must be alone, and needs one distinct parameter (-P <path>)
  param0 : this option must be alone, but the parameter should be put together (+*.gif)
  paramn : glues a preset or on/off onto -N, detaches a %-carrying template, refuses the rest, a cluster tail (1L0) included

  A glued value shares one HTS_CDLMAXSIZE buffer with its short form. Only
  param1, and paramn where it detaches, give the value the whole buffer. A
  front end bounding a glued value at HTS_CDLMAXSIZE accepts lengths this
  refuses.

  A name may appear twice, and the FIRST row wins, also for reverse lookups.

  The fifth column, which every row needs, is the danger class
  hts_words_dangerous() reads:
  harmless  : stays inside the mirror project
  dangerous : runs a command, loads code, reads or writes outside the
              project, or replays options the project stores
  address   : its value is a start URL or a filter, judged like one
*/
const char *const hts_optalias[][5] = {
  /*   {"","","",""}, */
  {"path", "-O", "param1", "output path", "dangerous"},
  {"mirror", "-w", "single", "", "harmless"},
  {"mirror-wizard", "-W", "single", "", "harmless"},
  {"get-files", "-g", "single", "", "harmless"},
  {"quiet", "-q", "single", "", "harmless"},
  {"mirrorlinks", "-Y", "single", "", "harmless"},
  {"proxy", "-P", "param1", "proxy name:port", "harmless"},
  {"bind", "-%b", "param1", "hostname to bind", "harmless"},
  {"httpproxy-ftp", "-%f", "onoff", "", "harmless"},
  {"depth", "-r", "param", "", "harmless"}, {"recurse-levels", "-r", "param", "", "harmless"},
  {"ext-depth", "-%e", "param", "", "harmless"},
  {"max-files", "-m", "param", "", "harmless"},
  {"max-size", "-M", "param", "", "harmless"},
  {"max-time", "-E", "param", "", "harmless"},
  {"max-rate", "-A", "param", "", "harmless"},
  {"max-pause", "-G", "param", "", "harmless"},
  {"sockets", "-c", "param", "number of simultaneous connections allowed", "harmless"},
    {"socket", "-c", "param", "number of simultaneous connections allowed", "harmless"},
    {"connection", "-c", "param", "number of simultaneous connections allowed", "harmless"},
  {"connection-per-second", "-%c", "param",
   "number of connection per second allowed", "harmless"},
  {"timeout", "-T", "param", "", "harmless"},
  {"retries", "-R", "param", "number of retries for non-fatal errors", "harmless"},
  {"min-rate", "-J", "param", "", "harmless"},
  {"host-control", "-H", "param", "", "harmless"},
  {"extended-parsing", "-%P", "onoff", "", "harmless"},
  {"near", "-n", "single", "", "harmless"},
  {"delayed-type-check", "-%N", "level", "", "harmless"},
  {"cached-delayed-type-check", "-%D", "onoff", "", "harmless"},
  {"delayed-type-check-always", "-%N2", "single", "", "harmless"},
  {"disable-security-limits", "-%!", "onoff", "", "dangerous"},
  {"test", "-t", "single", "", "harmless"},
  {"list", "-%L", "param1", "", "dangerous"},
  {"filterlist", "-%S", "param1", "", "dangerous"},
  {"urllist", "-%S", "param1", "deprecated, use filterlist", "dangerous"},
  {"language", "-%l", "param1", "", "harmless"}, {"lang", "-%l", "param1", "", "harmless"},
  {"accept", "-%a", "param1", "", "harmless"},
  {"headers", "-%X", "param1", "", "harmless"},
  {"browser-headers", "-%Q", "onoff",
   "send the headers the browser named by -F would send: its Accept "
   "values, header order, Sec-Fetch-* and, over HTTPS, client hints", "harmless"},
  {"structure", "-N", "paramn", "", "harmless"},
  {"user-structure", "-N", "param1", "", "harmless"},
  {"long-names", "-L", "param", "", "harmless"},
  {"keep-links", "-K", "param", "", "harmless"},
  {"mime-html", "-%M", "onoff", "", "harmless"}, {"mht", "-%M", "onoff", "", "harmless"},
  {"replace-external", "-x", "single", "", "harmless"},
  {"disable-passwords", "-%x", "onoff", "", "harmless"}, {"disable-password", "-%x",
                                               "onoff", "", "harmless"},
  {"include-query-string", "-%q", "onoff", "", "harmless"},
  {"strip-query", "-%g", "param1",
   "strip [host/pattern=]key1,key2,... from URLs", "harmless"},
  {"host-alias", "-%C", "param1",
   "fold other hostnames of one site onto it "
   "([scheme://]alias[,...]=[scheme://]host)", "harmless"},
  {"cookies-file", "-%K", "param1",
   "use a Netscape cookies.txt as the jar, rewritten at the end", "dangerous"},
  {"changes", "-%d", "onoff",
   "write hts-changes.json: what this crawl changed vs. the previous mirror", "harmless"},
  {"manifest", "-@M", "onoff",
   "write hts-manifest.jsonl: one JSON line per fetched file", "harmless"},
  {"events", "-@E", "onoff",
   "write hts-events.jsonl: one JSON line per refused URL, and a summary", "harmless"},
  {"stats-patterns", "-@P", "onoff",
   "report the crawl's URLs grouped by pattern, in the log and in --events", "harmless"},
  {"clean-urls", "-@U", "single",
   "save each page as a folder with index.html, and link to the folder "
   "(about/), for a mirror served by a web server", "harmless"},
  {"control", "-@C", "param1",
   "read JSON commands from this file: pause, resume, stop, status, add_url, "
   "setfilters", "dangerous"},
  {"control-hosts", "-@H", "param1",
   "the hosts --control commands may reach, comma-separated, host or "
   "host:port", "harmless"},
  {"control-idle", "-@I", "param",
   "seconds a --control crawl stays paused with no command before it stops", "harmless"},
  {"exit-outcome", "-@X", "onoff",
   "exit non-zero when the run did not complete, as hts-run.json says", "harmless"},
  {"sitemap", "-%m", "single",
   "seed the crawl from the start host's sitemap (robots.txt, then "
   "/sitemap.xml)", "harmless"},
  {"sitemap-url", "-%mu", "param1", "seed the crawl from this sitemap URL", "address"},
  {"warc", "-%r", "single", "write an ISO-28500 WARC/1.1 archive of the crawl", "harmless"},
  {"warc-file", "-%rf", "param1", "write a WARC archive to the given base name", "dangerous"},
  {"warc-max-size", "-%rs", "param1",
   "rotate the WARC archive once a segment passes N bytes (0: single file)", "harmless"},
  {"warc-cdx", "-%rc", "single",
   "write a sorted CDXJ index next to the WARC archive", "harmless"},
  {"warc-cdxj", "-%rc", "single", "", "harmless"},
  {"wacz", "-%rz", "single",
   "package the WARC archive, CDXJ index and pages as a WACZ file", "harmless"},
  {"single-file", "-%Z", "onoff",
   "after the mirror, inline each page's assets as data: URIs", "harmless"},
  {"single-file-max-size", "-%Zs", "param1",
   "per-asset cap for --single-file, in bytes (implies it; default 10485760)", "harmless"},
  {"why", "-%Y", "param1",
   "explain which filter rule accepts or rejects a URL, then exit", "harmless"},
  {"pause", "-%G", "param1",
   "random pause of MIN[:MAX] seconds between files", "harmless"},
  {"max-retry-after", "-%J", "param",
   "longest Retry-After delay obeyed, in seconds", "harmless"},
  {"mptcp", "-@m", "onoff",
   "carry connections over Multipath TCP where the system offers it", "harmless"},
  {"check-cert", "-@c", "onoff",
   "verify https certificates and host names against the system CA store", "harmless"},
  {"sandbox", "-@s", "onoff",
   "confine the crawl to its own folders, also for reads", "dangerous"},
  {"sandbox-read", "-@r", "param1",
   "folder --sandbox also lets the crawl read", "dangerous"},
  {"bundle-dir", "--bundle-dir", "param1",
   "folder where #httrack-bundle= names are read, not the project folder", "dangerous"},
  {"generate-errors", "-o", "level", "", "harmless"},
  {"do-not-generate-errors", "-o0", "single", "", "harmless"},
  {"purge-old", "-X", "onoff", "", "harmless"},
  {"cookies", "-b", "param", "", "harmless"},
  {"check-type", "-u", "param", "", "harmless"},
  {"assume", "-%A", "param1", "", "harmless"}, {"mimetype", "-%A", "param1", "", "harmless"},
  {"parse-java", "-j", "param", "", "harmless"},
  {"protocol", "-@i", "param", "", "harmless"},
  {"robots", "-s", "param", "", "harmless"},
  {"http-10", "-%h", "onoff", "", "harmless"}, {"http-1.0", "-%h", "onoff", "", "harmless"},
  {"keep-alive", "-%k", "onoff", "", "harmless"},
  {"build-top-index", "-%i", "onoff", "", "dangerous"},
  {"disable-compression", "-%z", "onoff", "", "harmless"},
  {"tolerant", "-%B", "onoff", "", "harmless"},
  {"updatehack", "-%s", "onoff", "", "harmless"}, {"sizehack", "-%s", "onoff", "", "harmless"},
  {"urlhack", "-%u", "onoff", "", "harmless"},
  {"keep-www-prefix", "-%j", "onoff", "", "harmless"},
  {"keep-double-slashes", "-%o", "onoff", "", "harmless"},
  {"keep-query-order", "-%y", "onoff", "", "harmless"},
  {"user-agent", "-F", "param1", "user-agent identity", "harmless"},
  {"referer", "-%R", "param1", "default referer URL", "harmless"},
  {"from", "-%E", "param1", "from email address", "harmless"},
  {"footer", "-%F", "param1", "", "harmless"},
  {"cache", "-C", "param",
   "cache mode (0 no cache, 1 read the cache first, 2 test for updates)", "harmless"},
  {"store-all-in-cache", "-k", "single", "", "harmless"},
  {"do-not-recatch", "-%n", "onoff", "", "harmless"},
  {"do-not-log", "-Q", "single", "", "harmless"},
  {"extra-log", "-z", "single", "", "harmless"},
  {"debug-log", "-Z", "single", "", "harmless"},
  {"verbose", "-v", "single", "", "harmless"},
  {"file-log", "-f", "single", "", "harmless"},
  {"single-log", "-f2", "single", "", "harmless"},
  {"index", "-I", "onoff", "", "harmless"},
  {"search-index", "-%I", "level", "", "harmless"},
  {"priority", "-p", "param", "", "harmless"},
  {"debug-headers", "-%H", "single", "", "harmless"},
  {"userdef-cmd", "-V", "param1", "", "dangerous"},
  {"callback", "-%W", "param1", "plug an external callback", "dangerous"}, {"wrapper", "-%W",
                                                               "param1",
                                                               "plug an external callback", "dangerous"},
  {"usercommand", "-V", "param1", "user-defined command", "dangerous"},
  {"display", "-%v", "level",
   "show files transferred and other funny realtime information", "harmless"},
  {"dos83", "-L0", "single", "", "harmless"},
  {"iso9660", "-L2", "single", "", "harmless"},
  {"disable-module", "-%w", "param1", "", "harmless"},
  {"no-background-on-suspend", "-y0", "single", "", "harmless"},
  {"background-on-suspend", "-y", "onoff", "", "harmless"},
  {"utf8-conversion", "-%T", "onoff", "", "harmless"},
  {"no-utf8-conversion", "-%T0", "single", "", "harmless"},
  /* */

  /* DEPRECATED */
  {"stay-on-same-dir", "-S", "single",
   "stay on the same directory - DEPRECATED", "harmless"},
  {"can-go-down", "-D", "single", "can only go down into subdirs - DEPRECATED", "harmless"},
  {"can-go-up", "-U", "single", "can only go to upper directories- DEPRECATED", "harmless"},
  {"can-go-up-and-down", "-B", "single",
   "can both go up&down into the directory structure - DEPRECATED", "harmless"},
  {"stay-on-same-address", "-a", "single",
   "stay on the same address - DEPRECATED", "harmless"},
  {"stay-on-same-domain", "-d", "single",
   "stay on the same principal domain - DEPRECATED", "harmless"},
  {"stay-on-same-tld", "-l", "single",
   "stay on the same TLD (eg: .com) - DEPRECATED", "harmless"},
  {"go-everywhere", "-e", "single", "go everywhere on the web - DEPRECATED", "harmless"},

  /* Badly documented */
  {"advanced-flushlogs", "-#f", "single", "", "dangerous"},
  {"advanced-maxfilters", "-#F", "param", "maximum number of scan rules", "dangerous"},
  {"version", "-#h", "single", "", "dangerous"},
  {"debug-scanstdin", "-#K", "single", "", "dangerous"},
  {"advanced-maxlinks", "-#L", "param", "maximum number of links (0 to disable limit)", "dangerous"},
  {"advanced-progressinfo", "-#p", "single", "deprecated", "dangerous"},
  {"catch-url", "-#P", "single", "catch complex URL through proxy", "dangerous"},
  /*{"debug-oldftp","-#R","single",""}, */
  {"debug-xfrstats", "-#T", "single", "", "dangerous"},
  {"advanced-wait", "-#u", "level", "", "dangerous"},
  {"debug-ratestats", "-#Z", "single", "", "dangerous"},
  {"fast-engine", "-#X", "onoff", "deprecated, no effect", "dangerous"},
  {"debug-overflows", "-#X0", "single", "deprecated, no effect", "dangerous"},
  {"debug-cache", "-#C", "param1", "List files in the cache", "dangerous"},
  {"extract-cache", "-#E", "single", "Extract meta-data", "dangerous"},
  {"debug-parsing", "-#d", "single", "debug: test parser", "dangerous"},
  {"repair-cache", "-#R", "single", "repair the damaged cache ZIP file", "dangerous"},
    {"repair", "-#R", "single", "", "dangerous"},

  /* STANDARD ALIASES */
  {"spider", "-p0C0I0t", "single", "", "harmless"},
  {"testsite", "-p0C0I0t", "single", "", "harmless"},
  {"testlinks", "-r1p0C0I0t", "single", "", "harmless"}, {"test", "-r1p0C0I0t", "single",
                                              "", "harmless"}, {"bookmark", "-r1p0C0I0t",
                                                    "single", "", "harmless"},
  {"mirror", "-w", "single", "", "harmless"},
  {"testscan", "-p0C0I0Q", "single", "", "harmless"}, {"scan", "-p0C0I0Q", "single", "", "harmless"},
    {"check", "-p0C0I0Q", "single", "", "harmless"},
  {"skeleton", "-p1", "single", "", "harmless"},
  {"preserve", "-%p", "single", "", "harmless"},
  {"get", "-qg", "single", "", "harmless"},
  {"update", "-iC2", "single", "", "dangerous"},
  {"continue", "-iC1", "single", "", "dangerous"}, {"restart", "-iC1", "single", "", "dangerous"},
  {"continue", "-i", "single", "", "dangerous"},     /* for help alias */
  {"sucker", "-r999", "single", "", "harmless"},
  {"help", "-h", "single", "", "harmless"}, {"documentation", "-h", "single", "", "harmless"}, {"doc",
                                                                        "-h",
                                                                        "single",
                                                                        "", "harmless"},
  {"wide", "-c32", "single", "", "harmless"},
  {"tiny", "-c1", "single", "", "harmless"},
  {"ultrawide", "-c48", "single", "", "harmless"},
  {"http10", "-%h", "onoff", "", "harmless"},
  {"filelist", "-%L", "param1", "", "dangerous"},
  /* END OF ALIASES */

  /* Filters */
  {"allow", "+", "param0", "allow filter", "address"},
  {"deny", "-", "param0", "deny filter", "address"},
  /* */

  /* URLs */
  {"add", "", "param0", "add URLs", "address"},
  /* */

  /* Internal */
  {"catchurl", "--catchurl", "single", "catch complex URL through proxy", "dangerous"},
  {"updatehttrack", "--updatehttrack", "single",
   "update HTTrack Website Copier", "dangerous"},
  {"clean", "--clean", "single", "clean up log files and cache", "harmless"},
  {"tide", "--clean", "single", "clean up log files and cache", "harmless"},
  {"allow-root", "--allow-root", "single",
   "run as root, which is refused otherwise", "dangerous"},
  {"autotest", "-#t", "single", "", "dangerous"},
  /* */

  {"", "", "", "", ""}
};
/* clang-format on */

/* Is TOKEN a short option glued to its number or to one more option (-r6,
   -%c0.5, -qO, -#test)? A longer cluster (-archive) is taken as a value. */
static hts_boolean optreal_glued(const char *token) {
  char name[8];
  size_t at = 1;
  int pieces = 0;

  if (token[0] != '-' || token[1] == '-')
    return HTS_FALSE;
  while (optcluster_next(token, &at, HTS_BUF(name))) {
    if (optreal_find(name) < 0)
      return HTS_FALSE;
    pieces++;
    at += strspn(token + at, "0123456789");
    while ((token[at] == '.' || token[at] == ',') &&
           hts_isdigit((unsigned char) token[at + 1]))
      at += 1 + strspn(token + at + 1, "0123456789");
  }
  return pieces > 0 && (pieces <= 2 || token[1] == '#');
}

/* Is TOKEN an option name, rather than a value that begins with '-'? */
static hts_boolean optreal_or_alias(const char *token) {
  const char *eq;
  size_t len;

  if (optreal_find(token) >= 0)
    return HTS_TRUE;
  if (token[0] != '-' || token[1] != '-')
    return HTS_FALSE;
  eq = strchr(token + 2, '=');
  len = eq != NULL ? (size_t) (eq - (token + 2)) : strlen(token + 2);
  return len != 0 && optalias_find_long(hts_span_at(token + 2, len)) >= 0;
}

/* Options whose value has always taken a glued spelling (-F -x1, #1179). */
/* clang-format off */
static const char *const dashvalue_opt[] = {
  "-%g", "-%C", "-%A", "-%F", "-%K", "-%L", "-%S", "-%rf", "-%X",
  "--bundle-dir", "-F", NULL
};
/* clang-format on */

/* Does TOKEN name an option, rather than the value of real option OPT? */
static hts_boolean optparam_names_option(const char *opt, const char *token) {
  int i;

  if (optreal_or_alias(token))
    return HTS_TRUE;
  for (i = 0; dashvalue_opt[i] != NULL; i++) {
    if (strcmp(opt, dashvalue_opt[i]) == 0)
      return HTS_FALSE;
  }
  return optreal_glued(token);
}

/* How the option at ARGV[N_ARG] fares for the parameter it needs. */
typedef enum {
  OPTPARAM_PRESENT,  /* a value follows */
  OPTPARAM_ABSENT,   /* nothing follows */
  OPTPARAM_AS_OPTION /* what follows was read as the next option */
} optparam_state;

static optparam_state optparam_check(int argc, const char *const *argv,
                                     int n_arg, const char *opt) {
  if (n_arg + 1 >= argc)
    return OPTPARAM_ABSENT;
  /* a value may begin with '-' (#1425), unless it names an option (#1179) */
  return optparam_names_option(opt, argv[n_arg + 1]) ? OPTPARAM_AS_OPTION
                                                     : OPTPARAM_PRESENT;
}

/* The short form the --wide-/--tiny- prefix glues onto the alias it prefixes,
   read from the --wide/--tiny row itself so the two cannot drift ("c32"). */
static const char *optalias_prefix_count(const char *name) {
  const int pos = optalias_find(name);

  return pos >= 0 && hts_optalias[pos][1][0] == '-' ? hts_optalias[pos][1] + 1
                                                    : "";
}

/* What a --wide-/--tiny- prefix does where the count cannot be glued on.
   0: apply the alias without the count and warn. 1: refuse the option. */
#define OPTALIAS_PREFIX_STRICT 0

/* Can a count be glued onto the alias, as in -w -> -wc32? It refuses values,
   long forms, -% and -# (-%r plus c is -%rc), a -c cluster, and -h. */
static hts_boolean optalias_clusters(hts_optclass type, const char *command) {
  size_t i;

  if (type != HTS_OPT_SINGLE && type != HTS_OPT_ONOFF && type != HTS_OPT_LEVEL)
    return HTS_FALSE;
  if (command[0] != '-' || command[1] == '\0' || strcmp(command, "-h") == 0)
    return HTS_FALSE;
  for (i = 1; command[i] != '\0'; i++) {
    if (command[i] == 'c' || !hts_isalnum((unsigned char) command[i]))
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Whether the digit run at RUN converts to at most MAX. */
static hts_boolean optalias_run_fits(const char *run, LLint max) {
  LLint value;

  errno = 0;
  value = strtoll(run, NULL, 10);
  return errno != ERANGE && value <= max ? HTS_TRUE : HTS_FALSE;
}

/* Suffix the short form takes for a value ("0", "2", or none), or NULL when
   the class refuses it: onoff reads 0/1 only, level reads a number. */
static const char *optalias_suffix(hts_optclass type, const char *value) {
  const hts_boolean level = type == HTS_OPT_LEVEL ? HTS_TRUE : HTS_FALSE;

  if (!level && type != HTS_OPT_ONOFF)
    return NULL;
  if (level && hts_isdigit((unsigned char) value[0])) {
    size_t i;

    for (i = 0; hts_isdigit((unsigned char) value[i]); i++) {
    }
    /* a level reaches sscanf("%d") too, so bound it by what that holds */
    return value[i] == '\0' && optalias_run_fits(value, INT_MAX) ? value : NULL;
  }
  if (strcmp(value, "0") == 0 || strcmp(value, "off") == 0)
    return "0";
  if (strcmp(value, "1") == 0 || strcmp(value, "on") == 0)
    return ""; /* enabling is what the bare flag already means */
  return NULL;
}

hts_boolean optalias_digits_fit(hts_span digits) {
  return hts_span_trim(digits, "0", "").len <= HTS_SAVENAME_PRESET_MAX_DIGITS;
}

/* A bare digit run -N reads as a preset number. */
static hts_boolean optalias_is_digits(const char *value) {
  size_t i;

  for (i = 0; value[i] != '\0'; i++) {
    if (!hts_isdigit((unsigned char) value[i]))
      return HTS_FALSE;
  }
  return i != 0 && optalias_digits_fit(hts_span_at(value, i));
}

/* Whether a "paramn" value glues onto the short form: a preset, or on/off. */
static hts_boolean optalias_paramn_glues(const char *value) {
  if (strcmp(value, "on") == 0 || strcmp(value, "off") == 0)
    return HTS_TRUE;
  return optalias_is_digits(value);
}

/* A preset carrying more short options behind it (--structure=1L0): one value
   asking for two things. A path separator or an extension dot means a user
   template instead (#1380). */
static hts_boolean optalias_paramn_cluster_tail(const char *value) {
  size_t i;

  for (i = 0; hts_isdigit((unsigned char) value[i]); i++) {
  }
  if (i == 0 || value[i] == '\0' || !optalias_digits_fit(hts_span_at(value, i)))
    return HTS_FALSE;
  return strchr(value + i, '/') == NULL && strchr(value + i, '.') == NULL
             ? HTS_TRUE
             : HTS_FALSE;
}

/* The one separator a "param" short form reads besides digits: -m takes N,N2
   and -%c a rate with a decimal point. */
static char optalias_param_separator(const char *command) {
  if (strcmp(command, "-m") == 0)
    return ',';
  if (strcmp(command, "-%c") == 0)
    return '.';
  return '\0';
}

/* The widest value the short form's own parser holds: -m, -M and -G read an
   LLint, and -%c a float no strtoll-sized run overflows. */
static LLint optalias_param_max(const char *command) {
  if (strcmp(command, "-m") == 0 || strcmp(command, "-M") == 0 ||
      strcmp(command, "-G") == 0 || strcmp(command, "-%c") == 0)
    return INT64_MAX;
  return INT_MAX;
}

/* Can the short form COMMAND read VALUE glued onto it? Anything else spills
   the tail into the cluster loop (--sockets=8I0 reaches -I0). */
static hts_boolean optalias_param_takes(const char *command,
                                        const char *value) {
  const char sep = optalias_param_separator(command);
  const LLint max = optalias_param_max(command);
  hts_boolean digit = HTS_FALSE, split = HTS_FALSE;
  size_t i, start = 0;

  if (strcmp(value, "on") == 0 || strcmp(value, "off") == 0)
    return HTS_TRUE;
  for (i = 0;; i++) {
    if (hts_isdigit((unsigned char) value[i])) {
      digit = HTS_TRUE;
      continue;
    }
    /* the run just ended, if it held anything: -m and -%c carry two */
    if (i > start && !optalias_run_fits(value + start, max))
      return HTS_FALSE;
    if (value[i] == '\0')
      break;
    if (value[i] != sep || split || !hts_isdigit((unsigned char) value[i + 1]))
      return HTS_FALSE;
    split = HTS_TRUE;
    start = i + 1;
  }
  return digit;
}

/* The row's help line, indented and terminated, or nothing where it has none:
   19 param rows carry no help and the tab alone read as a truncated message. */
static const char *optalias_help_line(hts_buf dest, const char *name) {
  const char *const help = optalias_help(name);

  if (help == NULL || help[0] == '\0')
    dest.p[0] = '\0';
  else
    hts_buf_printf_clip(dest, "\t%s\n", help);
  return dest.p;
}

/* Tell the user why SPELLING did not get the parameter REAL needs. The run
   dies here, before any log file exists. No spelling is suggested. */
static void optparam_error(optparam_state state, const char *spelling,
                           const char *real, const char *next,
                           hts_buf return_error) {
  const int pos = optreal_find(real);
  char help[256];

  /* by long name: optalias_help() looks the short form up in vain */
  optalias_help_line(HTS_BUF(help), pos >= 0 ? hts_optalias[pos][0] : real);
  if (state == OPTPARAM_ABSENT)
    hts_buf_printf_clip(return_error,
                        "Syntax error:\n\tOption %s needs to be followed by a "
                        "parameter: %s <param>\n%s",
                        spelling, spelling, help);
  else if (optparam_names_option(real, next))
    hts_buf_printf_clip(
        return_error,
        "Syntax error:\n\tOption %s takes a value, and the next "
        "word \"%s\" names an option\n%s",
        spelling, next, help);
  else
    hts_buf_printf_clip(
        return_error,
        "Syntax error:\n\tOption %s takes a value, and the next "
        "word \"%s\" begins with '-', so it was read as the next "
        "option\n%s",
        spelling, next, help);
}

/* Report that --name refuses param, and ask to remove its quotes if it has
   any. */
static void optvalue_error(const char *name, const char *param,
                           hts_buf return_error) {
  char help[256];

  optalias_help_line(HTS_BUF(help), name);
  if (hts_is_quoted(hts_span_of(param)))
    hts_buf_printf_clip(return_error,
                        "Syntax error:\n\tOption --%s: %s " HTS_QUOTED_HINT
                        "\n%s",
                        name, param, help);
  else
    hts_buf_printf_clip(
        return_error,
        "Syntax error:\n\tOption --%s does not take the value %s\n%s", name,
        param, help);
}

/*
  Check for alias in command-line
  argc,argv     as in main()
  n_arg         argument position
  return_argv   a char[2][] where to put result
  return_error  the syntax error, or a warning the caller shows and carries on

  return value: number of arguments treated (0 if error)
*/
int optalias_check(int argc, const char *const *argv, int n_arg,
                   int *return_argc, char **return_argv,
                   size_t return_argv_size, hts_buf return_error) {
  return_error.p[0] = '\0';
  *return_argc = 1;
  if (argv[n_arg][0] == '-')
    if (argv[n_arg][1] == '-') {
      /* sized to HTS_CDLMAXSIZE: a long-form option value (--user-agent,
         --headers, ...) is copied into param, and the value is bounded by the
         general per-argument check in htscoremain.c (HTS_CDLMAXSIZE) */
      char command[HTS_CDLMAXSIZE];
      char param[HTS_CDLMAXSIZE];
      char addcommand[256];

      /* */
      char *position;
      const char *addname = NULL;
      int need_param = 1;
      hts_boolean negated = HTS_FALSE, detached;

      int pos;

      command[0] = param[0] = addcommand[0] = '\0';

      /* --sockets=8 */
      if ((position = strchr(argv[n_arg], '='))) {
        /* Copy command */
        strncatbuff(command, argv[n_arg] + 2,
                    (int) (position - (argv[n_arg] + 2)));
        /* Copy parameter */
        strcpybuff(param, position + 1);
      }
      /* --nocache, unless the whole name is an alias (--no-utf8-conversion) */
      else if (strncmp(argv[n_arg] + 2, "no", 2) == 0 &&
               optalias_find(argv[n_arg] + 2) < 0) {
        strcpybuff(command, argv[n_arg] + 4);
        strcpybuff(param, "0");
        negated = HTS_TRUE;
      }
      /* --sockets 8 */
      else {
        /* --wide-mirror is --mirror carrying --wide's connection count */
        if (strncmp(argv[n_arg] + 2, "wide-", 5) == 0)
          addname = "wide";
        else if (strncmp(argv[n_arg] + 2, "tiny-", 5) == 0)
          addname = "tiny";
        if (addname != NULL) {
          strlcpybuff(addcommand, optalias_prefix_count(addname),
                      sizeof(addcommand));
          strcpybuff(command, argv[n_arg] + 7);
        } else
          strcpybuff(command, argv[n_arg] + 2);
        need_param = 2;
      }

      /* Now solve the alias */
      pos = optalias_find(command);
      if (pos >= 0) {
        const hts_optclass cls = optclass_of(pos);

        /* Copy real name */
        strcpybuff(command, hts_optalias[pos][1]);
        /* Say so where the expansion cannot carry the prefix, rather than
           drop the count in silence */
        if (addcommand[0] != '\0' && !optalias_clusters(cls, command)) {
#if OPTALIAS_PREFIX_STRICT
          hts_buf_printf_clip(
              return_error,
              "Syntax error:\n\tThe %s- prefix does not apply to "
              "--%s: write --%s --%s instead\n",
              addname, hts_optalias[pos][0], addname, hts_optalias[pos][0]);
          return 0;
#else
          hts_buf_printf_clip(
              return_error,
              "Warning: the %s- prefix cannot add its connection "
              "count to --%s, so --%s runs without it; write "
              "--%s --%s instead",
              addname, hts_optalias[pos][0], hts_optalias[pos][0], addname,
              hts_optalias[pos][0]);
          addcommand[0] = '\0';
#endif
        }
        /* With parameters? */
        if (optclass_takes_param(cls)) {
          /* Copy parameters? */
          if (need_param == 2) {
            const optparam_state state =
                optparam_check(argc, argv, n_arg, command);

            if (state != OPTPARAM_PRESENT) {
              optparam_error(state, argv[n_arg], command,
                             state == OPTPARAM_ABSENT ? "" : argv[n_arg + 1],
                             return_error);
              return 0;
            }
            strcpybuff(param, argv[n_arg + 1]);
            need_param = 2;
          }
        }
        /* a detached value, but only a word that cannot be a URL of its own */
        else if (need_param == 2 && n_arg + 1 < argc &&
                 optalias_suffix(cls, argv[n_arg + 1]) != NULL)
          strcpybuff(param, argv[n_arg + 1]);
        else
          need_param = 1;

        /* A cluster tail hides a second option in one value, and a %-free
           template maps every URL onto one name; --user-structure takes
           both. */
        if (cls == HTS_OPT_PARAMN && param[0] != '\0' &&
            !optalias_paramn_glues(param) &&
            (optalias_paramn_cluster_tail(param) ||
             strchr(param, '%') == NULL)) {
          optvalue_error(hts_optalias[pos][0], param, return_error);
          return 0;
        }

        /* Final result */

        /* Alone (-P /tmp), or a paramn value -N cannot take glued */
        detached = cls == HTS_OPT_PARAM1 ||
                   (cls == HTS_OPT_PARAMN && !optalias_paramn_glues(param));

        /* Every other class glues the value onto the short form in one
           buffer, where strlcatbuff aborts rather than clips. */
        if (!detached && strlen(param) >= return_argv_size - strlen(command)) {
          optvalue_error(hts_optalias[pos][0], param, return_error);
          return 0;
        }

        if (detached) {
          strlcpybuff(return_argv[0], command, return_argv_size);
          strlcpybuff(return_argv[1], param, return_argv_size);
          *return_argc = 2;     /* 2 parameters returned */
        }
        /* Alone with parameter (+*.gif) */
        else if (cls == HTS_OPT_PARAM0) {
          /* Command */
          strlcpybuff(return_argv[0], command, return_argv_size);
          strlcatbuff(return_argv[0], param, return_argv_size);
        }
        /* Together (-c8) */
        else {
          /* Command */
          strlcpybuff(return_argv[0], command, return_argv_size);
          /* Parameters accepted */
          if (optclass_takes_param(cls)) {
            /* refuse rather than glue on a value the short form cannot
               read (#1426); "paramn" reads a template too, and rules its
               own values out above */
            if (cls == HTS_OPT_PARAM && param[0] != '\0' &&
                !optalias_param_takes(command, param)) {
              optvalue_error(hts_optalias[pos][0], param, return_error);
              return 0;
            }
            /* --cache=off or --index=on */
            if (strcmp(param, "off") == 0)
              strlcatbuff(return_argv[0], "0", return_argv_size);
            else if (strcmp(param, "on") == 0) {
              /* a bare -N reads the next word as a template and would eat the
                 URL, so "on" names the default preset instead (#1434) */
              if (cls == HTS_OPT_PARAMN)
                strlcatbuff(return_argv[0], "0", return_argv_size);
            } else
              strlcatbuff(return_argv[0], param, return_argv_size);
          } else if (param[0] != '\0') {
            const char *const suffix = optalias_suffix(cls, param);

            /* refuse rather than drop: a dropped --index=0 reads back as the
               enabling bare --index */
            if (suffix == NULL) {
              if (negated)
                hts_buf_printf_clip(return_error, "Unknown option: %s\n",
                                    argv[n_arg] + 2);
              else
                optvalue_error(hts_optalias[pos][0], param, return_error);
              return 0;
            }
            strlcatbuff(return_argv[0], suffix, return_argv_size);
          }
          /* --wide-mirror: -w with the count clustered onto it (-wc32) */
          strlcatbuff(return_argv[0], addcommand, return_argv_size);
          *return_argc = 1;     /* 1 parameter returned */
        }
      } else {
        hts_buf_printf_clip(return_error, "Unknown option: %s\n", command);
        return 0;
      }
      return need_param;
    }

  /* Check -O <path> */
  {
    int pos;

    if ((pos = optreal_find(argv[n_arg])) >= 0) {
      const hts_optclass cls = optclass_of(pos);

      /* -N 1 is preset 1; anything else, or a run too long to glue, stays
         detached for case 'N' (a template may open with a digit: -N 2col) */
      if (cls == HTS_OPT_PARAMN && n_arg + 1 < argc &&
          optalias_is_digits(argv[n_arg + 1]) &&
          strlen(argv[n_arg + 1]) < return_argv_size - strlen(argv[n_arg])) {
        strlcpybuff(return_argv[0], argv[n_arg], return_argv_size);
        strlcatbuff(return_argv[0], argv[n_arg + 1], return_argv_size);
        *return_argc = 1;
        return 2;
      }
      /* -N DIGITS is a preset; any other next word not naming an option is
         the template the parse loop takes (htscoremain.c case 'N'), so it is
         never a URL. Keep both tests in step. */
      if (cls == HTS_OPT_PARAMN &&
          optparam_check(argc, argv, n_arg, argv[n_arg]) == OPTPARAM_PRESENT) {
        strlcpybuff(return_argv[0], argv[n_arg], return_argv_size);
        strlcpybuff(return_argv[1], argv[n_arg + 1], return_argv_size);
        *return_argc = 2;
        return 2;
      }
      if ((cls == HTS_OPT_PARAM1) || (cls == HTS_OPT_PARAM0)) {
        const optparam_state state =
            optparam_check(argc, argv, n_arg, argv[n_arg]);

        if (state != OPTPARAM_PRESENT) {
          optparam_error(state, argv[n_arg], argv[n_arg],
                         state == OPTPARAM_ABSENT ? "" : argv[n_arg + 1],
                         return_error);
          return 0;
        }
        /* Copy parameters */
        strlcpybuff(return_argv[0], argv[n_arg], return_argv_size);
        strlcpybuff(return_argv[1], argv[n_arg + 1], return_argv_size);
        /* And return */
        *return_argc = 2;       /* 2 parameters returned */
        return 2;               /* 2 parameters used */
      }
    }
  }

  /* Copy and return other unknown option */
  strlcpybuff(return_argv[0], argv[n_arg], return_argv_size);
  return 1;
}

int optalias_find_long(hts_span name) {
  char buf[64];
  int pos;

  if (!hts_buf_put_span(HTS_BUF(buf), name))
    return -1;
  if ((pos = optalias_find(buf)) >= 0)
    return pos;
  if (strncmp(buf, "no", 2) == 0 && (pos = optalias_find(buf + 2)) >= 0)
    return pos;
  return strncmp(buf, "wide-", 5) == 0 || strncmp(buf, "tiny-", 5) == 0
             ? optalias_find(buf + 5)
             : -1;
}

/* Finds the <token> option alias and returns the index, or -1 if failed */
int optalias_find(const char *token) {
  if (token[0] != '\0') {
    int i = 0;

    while(hts_optalias[i][0][0] != '\0') {
      if (strcmp(token, hts_optalias[i][0]) == 0) {
        return i;
      }
      i++;
    }
  }
  return -1;
}

/* Finds the <token> real option and returns the index, or -1 if failed */
int optreal_find(const char *token) {
  /* -O followed by digits (-O1) is -O, and still takes the path after it */
  if (strncmp(token, "-O", 2) == 0 && token[2] != '\0' &&
      strspn(token + 2, "0123456789") == strlen(token + 2))
    token = "-O";
  if (token[0] != '\0') {
    int i = 0;

    while(hts_optalias[i][0][0] != '\0') {
      if (strcmp(token, hts_optalias[i][1]) == 0) {
        return i;
      }
      i++;
    }
  }
  return -1;
}

hts_boolean optcluster_next(const char *token, size_t *at, hts_buf name) {
  const size_t i = *at;
  size_t len;

  if (name.size < 5 || token[i] == '\0')
    return HTS_FALSE;
  len = strchr("%&@#", token[i]) != NULL && token[i + 1] != '\0' ? 2 : 1;
  name.p[0] = '-';
  memcpy(name.p + 1, token + i, len);
  name.p[len + 1] = '\0';
  /* -&P is -%P */
  if (name.p[1] == '&' && len == 2)
    name.p[1] = '%';
  /* a sub-letter naming an option of its own: -%rf, -%Zs */
  if (len == 2 && hts_isalpha((unsigned char) token[i + 2])) {
    name.p[3] = token[i + 2];
    name.p[4] = '\0';
    if (optreal_find(name.p) >= 0)
      len = 3;
    else
      name.p[3] = '\0';
  }
  *at = i + len;
  /* a -%c rate is one value, so a letter in it is not an option (-%cinf) */
  if (strcmp(name.p, "-%c") == 0) {
    double rate;

    *at += optrate_read(token + *at, &rate);
  }
  return HTS_TRUE;
}

/* 10^0 to 10^22, every one exact in a double */
static const double optnum_pow10[] = {
    1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,  1e10, 1e11,
    1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};

double hts_strtod_c(const char *s, const char **end) {
  const char *p = s;
  uint64_t m = 0;
  int digits = 0, sig = 0, scale = 0, neg = 0;
  double v;

  while (hts_isspace(*p))
    p++;
  if (*p == '+' || *p == '-')
    neg = *p++ == '-';
  for (; hts_isdigit(*p); p++, digits++) {
    if (sig < 19) {
      m = m * 10 + (uint64_t) (*p - '0');
      sig += m != 0;
    } else {
      scale++;
    }
  }
  if (*p == '.') {
    for (p++; hts_isdigit(*p); p++, digits++) {
      if (sig < 19) {
        m = m * 10 + (uint64_t) (*p - '0');
        sig += m != 0;
        scale--;
      }
    }
  }
  if (digits == 0) {
    if (end != NULL)
      *end = s;
    return 0;
  }
  if (*p == 'e' || *p == 'E') {
    const char *q = p + 1;
    int eneg = 0, e = 0;

    if (*q == '+' || *q == '-')
      eneg = *q++ == '-';
    if (hts_isdigit(*q)) {
      /* past 1000 the result is already 0 or infinite */
      for (; hts_isdigit(*q); q++)
        if (e < 1000)
          e = e * 10 + (*q - '0');
      scale += eneg ? -e : e;
      p = q;
    }
  }
  /* 0.0700000 is 7e-2, so trailing zeros cannot leave the exact path below */
  while (m != 0 && m % 10 == 0 && scale < 0) {
    m /= 10;
    scale++;
  }
  v = (double) m;
  /* one operation on exact operands rounds correctly, as strtod() does */
  if (m < ((uint64_t) 1 << 53) && scale >= -22 && scale <= 22) {
    v = scale < 0 ? v / optnum_pow10[-scale] : v * optnum_pow10[scale];
  } else {
    for (; scale > 0; scale--)
      v *= 10;
    for (; scale < 0; scale++)
      v /= 10;
  }
  if (end != NULL)
    *end = p;
  return neg ? -v : v;
}

int optpause_read(const char *val, double *pmin, double *pmax) {
  const char *end;

  int n = 1;

  *pmin = hts_strtod_c(val, &end);
  if (end == val)
    return 0;
  if (*end == ':') {
    val = end + 1;
    *pmax = hts_strtod_c(val, &end);
    if (end == val)
      return 0;
    n = 2;
  }
  while (hts_isspace(*end))
    end++;
  return *end == '\0' ? n : 0;
}

size_t optrate_read(const char *val, double *rate) {
  const char *end;
  const double v = hts_strtod_c(val, &end);
  const char *first = val;
  hts_boolean hex;

  while (hts_isspace(*first))
    first++;
  if (*first == '+' || *first == '-')
    first++;
  /* 0x5 is hex, but 5x and 1.0x are a rate then the -x option */
  hex = end == first + 1 && *first == '0' && (*end == 'x' || *end == 'X');

  /* leftover number characters (5,5 or 1.2.3) make the whole value bad */
  if (end == val || !(v >= 0 && v <= FLT_MAX) || hex ||
      (*end != '\0' && strchr("0123456789.,", *end) != NULL)) {
    *rate = -1;
    return strlen(val);
  }
  *rate = v;
  return (size_t) (end - val);
}

const hts_optdanger_row hts_optdanger_short_only[] = {
    {"-%O", HTS_OPTDANGER_HARMLESS}, /* no longer supported, only warns */
    {"-%t", HTS_OPTDANGER_HARMLESS},
    /* the refused old setuid, listed so every spelling has a class */
    {"-%U", HTS_OPTDANGER_DANGEROUS},
    {NULL, HTS_OPTDANGER_UNSET}};

hts_optdanger optdanger_of(int p) {
  static const char *const names[] = {"harmless", "dangerous", "address"};
  static const hts_optdanger values[] = {
      HTS_OPTDANGER_HARMLESS, HTS_OPTDANGER_DANGEROUS, HTS_OPTDANGER_ADDRESS};
  size_t i;

  for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
    if (strcmp(hts_optalias[p][4], names[i]) == 0)
      return values[i];
  return HTS_OPTDANGER_UNSET;
}

hts_optdanger optdanger_short(const char *name) {
  const int pos = optreal_find(name);
  int i;

  if (pos >= 0)
    return optdanger_of(pos);
  for (i = 0; hts_optdanger_short_only[i].name != NULL; i++)
    if (strcmp(name, hts_optdanger_short_only[i].name) == 0)
      return hts_optdanger_short_only[i].danger;
  return HTS_OPTDANGER_UNSET;
}

hts_boolean optexposes_bundle(const char *name) {
  return strcmp(name, "-P") == 0 || strcmp(name, "-%X") == 0 ||
         strcmp(name, "-&X") == 0;
}

const char *optreal_value(int p) { return hts_optalias[p][1]; }

const char *optalias_value(int p) { return hts_optalias[p][0]; }

static const struct {
  hts_optclass cls;
  const char *name;
} optclass_names[] = {
    {HTS_OPT_SINGLE, "single"}, {HTS_OPT_ONOFF, "onoff"},
    {HTS_OPT_LEVEL, "level"},   {HTS_OPT_PARAM, "param"},
    {HTS_OPT_PARAM1, "param1"}, {HTS_OPT_PARAM0, "param0"},
    {HTS_OPT_PARAMN, "paramn"},
};

hts_optclass optclass_of(int p) {
  size_t i;

  for (i = 0; i < sizeof(optclass_names) / sizeof(optclass_names[0]); i++) {
    if (strcmp(hts_optalias[p][2], optclass_names[i].name) == 0)
      return optclass_names[i].cls;
  }
  return HTS_OPT_UNKNOWN;
}

const char *optclass_name(hts_optclass cls) {
  size_t i;

  for (i = 0; i < sizeof(optclass_names) / sizeof(optclass_names[0]); i++) {
    if (optclass_names[i].cls == cls)
      return optclass_names[i].name;
  }
  return "unknown";
}

hts_boolean optclass_takes_param(hts_optclass cls) {
  return cls == HTS_OPT_PARAM || cls == HTS_OPT_PARAM1 ||
                 cls == HTS_OPT_PARAM0 || cls == HTS_OPT_PARAMN
             ? HTS_TRUE
             : HTS_FALSE;
}

/* Help for option <token>, empty if not available, or NULL if unknown <token> */
const char *optalias_help(const char *token) {
  int pos = optalias_find(token);

  if (pos >= 0)
    return hts_optalias[pos][3];
  else
    return NULL;
}

/* Largest slot count whose byte size can not wrap. */
#define CMDL_MAX_SLOTS ((int) (INT_MAX / sizeof(char *)))

/* Grow the slot array to hold at least count entries, leaving cmd unchanged
   if it cannot. */
static hts_boolean cmdl_reserve(cmdl_argv *cmd, int count) {
  char **slots;
  hts_boolean *flags;
  int *spans;
  int capacity;

  if (count <= cmd->capacity)
    return HTS_TRUE;
  if (count > CMDL_MAX_SLOTS) /* count alone: the product below can not wrap */
    return HTS_FALSE;
  /* double, so rebuilding an n-token command line stays amortized O(n) */
  capacity =
      cmd->capacity <= CMDL_MAX_SLOTS / 2 ? cmd->capacity * 2 : CMDL_MAX_SLOTS;
  if (capacity < count)
    capacity = count;
  slots = (char **) realloct(cmd->argv, sizeof(char *) * (size_t) capacity);
  if (slots == NULL)
    return HTS_FALSE;
  cmd->argv = slots;
  /* hts_boolean is no wider than a pointer, so this cannot wrap either */
  flags = (hts_boolean *) realloct(cmd->param,
                                   sizeof(hts_boolean) * (size_t) capacity);
  if (flags == NULL) /* argv stays grown; capacity does not, so it is retried */
    return HTS_FALSE;
  cmd->param = flags;
  spans = (int *) realloct(cmd->span, sizeof(int) * (size_t) capacity);
  if (spans == NULL)
    return HTS_FALSE;
  cmd->span = spans;
  cmd->capacity = capacity;
  return HTS_TRUE;
}

hts_boolean cmdl_init(cmdl_argv *cmd, int slots) {
  memset(cmd, 0, sizeof(*cmd));
  if (!cmdl_reserve(cmd, slots)) {
    cmdl_free(cmd);
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

void cmdl_free(cmdl_argv *cmd) {
  hts_arena_free(&cmd->tokens);
  freet(cmd->argv);
  freet(cmd->param);
  freet(cmd->span);
  memset(cmd, 0, sizeof(*cmd));
}

hts_boolean cmdl_ins(cmdl_argv *cmd, const char *token, int pos) {
  char *copy;
  int i;

  assertf(pos >= 0 && pos <= cmd->argc);
  /* argc <= capacity <= CMDL_MAX_SLOTS holds here, so argc + 1 can not wrap */
  if (!cmdl_reserve(cmd, cmd->argc + 1))
    return HTS_FALSE;
  copy = hts_arena_strdup(&cmd->tokens, token);
  if (copy == NULL)
    return HTS_FALSE;
  for (i = cmd->argc; i > pos; i--) {
    cmd->argv[i] = cmd->argv[i - 1];
    cmd->param[i] = cmd->param[i - 1];
    cmd->span[i] = cmd->span[i - 1];
  }
  cmd->argv[pos] = copy;
  cmd->param[pos] = HTS_FALSE;
  cmd->span[pos] = 0;
  cmd->argc++;
  return HTS_TRUE;
}

void cmdl_del(cmdl_argv *cmd, int pos) {
  int i;

  assertf(pos >= 0 && pos < cmd->argc);
  for (i = pos; i + 1 < cmd->argc; i++) {
    cmd->argv[i] = cmd->argv[i + 1];
    cmd->param[i] = cmd->param[i + 1];
    cmd->span[i] = cmd->span[i + 1];
  }
  cmd->argc--;
}

hts_boolean cmdl_add(cmdl_argv *cmd, const char *token) {
  return cmdl_ins(cmd, token, cmd->argc);
}

void cmdl_mark_param(cmdl_argv *cmd, int pos) {
  assertf(pos >= 0 && pos < cmd->argc);
  cmd->param[pos] = HTS_TRUE;
}

/* Fold an rc VALUE for option KEY: -%A and -%w values are lowercased; a
   free-text (param1) "(none)" is read in any case, quoted or not; any other
   option reads on/off in any case, and unquotes them only for a switch or
   a level. */
static void optinclude_fold(const char *key, char *value) {
  static const char *const onoff[] = {HTS_SPAN_WORDS("on", "off")};
  static const char *const none[] = {HTS_SPAN_WORDS(HTS_NOPARAM)};
  const char *const *keywords;
  const char *word = value;
  size_t len = strlen(value);
  hts_optclass type;
  hts_boolean unquote;
  int pos = optalias_find(key), i;

  if (pos < 0)
    return;
  /* these options match their value case-sensitively in lowercase */
  if (strcmp(hts_optalias[pos][1], "-%A") == 0 ||
      strcmp(hts_optalias[pos][1], "-%w") == 0) {
    hts_lowcase(value);
    return;
  }
  type = optclass_of(pos);
  if (type == HTS_OPT_PARAM0)
    return;
  keywords = type == HTS_OPT_PARAM1 ? none : onoff;
  unquote = keywords == none || type == HTS_OPT_ONOFF || type == HTS_OPT_LEVEL;
  if (unquote && len >= 2 && value[0] == '"' && value[len - 1] == '"') {
    word++;
    len -= 2;
  }
  i = hts_span_index_ci(hts_span_at(word, len), keywords);
  if (i >= 0)
    memcpy(value, keywords[i], len + 1);
}

/* Include a file to the current command line */
/* example:
  set sockets 8
  index on
  allow *.gif
  deny ad.*
*/
/* Note: NOT utf-8 */
cmdl_file_result optinclude_file(const char *name, cmdl_argv *cmd) {
  FILE *fp;

  fp = fopen(name, "rb");
  if (fp) {
    char line[256];
    int insert_after = 1;       /* first, insert after program filename */

    while(!feof(fp)) {
      char *a, *b;
      int result;

      /* a clipped option can mean something else, so it is skipped */
      if (hts_readline(fp, HTS_BUF_N(line, 250), HTS_LINE_DROP_FF)) {
        fprintf(stderr, "* %s: line too long, ignored\n", name);
        continue;
      }
      /* trim first: a blank line is skipped, not parsed as an option */
      hts_rtrim(line, HTS_REALSPACES);
      a = line;
      a += strspn(a, HTS_REALSPACES);
      if (*a != '\0') {
        /* no comment line: # // ; even indented */
        if (strchr("#/;", *a) == NULL) {
          /* jump "set " and spaces */
          if (hts_strncasecmp(a, "set", 3) == 0 && is_realspace(a[3]))
            a += 4;
          a += strspn(a, HTS_REALSPACES);

          /* the option ends at a space or '=', so a '=' in the value stays */
          b = a + strcspn(a, HTS_REALSPACES "=");
          if (*b) {
            const hts_boolean equal = *b == '=';

            *b++ = '\0';
            b += strspn(b, HTS_REALSPACES);
            /* skip the '=' of "key = value" */
            if (!equal && *b == '=') {
              b++;
              b += strspn(b, HTS_REALSPACES);
            }
          }
          /* a is now the option, b the parameter */
          hts_lowcase(a);
          optinclude_fold(a, b);

          {
            int return_argc;
            char return_error[256];
            char _tmp_argv[4][HTS_CDLMAXSIZE];
            char *tmp_argv[4];
            hts_boolean quote_ok = HTS_TRUE;

            tmp_argv[0] = _tmp_argv[0];
            tmp_argv[1] = _tmp_argv[1];
            tmp_argv[2] = _tmp_argv[2];
            tmp_argv[3] = _tmp_argv[3];
            strcpybuff(_tmp_argv[0], "--");
            strcatbuff(_tmp_argv[0], a);
            strcpybuff(_tmp_argv[1], b);

            result = optalias_check(
                2, (const char *const *) tmp_argv, 0, &return_argc,
                (tmp_argv + 2), sizeof(_tmp_argv[0]), HTS_BUF(return_error));
            /* strip a value's quote pair, but -O decodes its own quotes */
            if (result && return_argc > 1 && strncmp(tmp_argv[2], "-O", 2) != 0)
              quote_ok = hts_unquote_arg(tmp_argv[3]);
            if (!result) {
              printf("%s\n", return_error);
            } else if (!quote_ok) {
              fprintf(stderr, "* %s: missing quote in %s, ignored\n", name,
                      tmp_argv[3]);
            } else {
              if (return_error[0] != '\0')
                fprintf(stderr, "* %s\n", return_error);
              /* Insert the option and its parameter after the ones already
                 inserted, so that the file order is preserved */
              if (!cmdl_ins(cmd, tmp_argv[2], insert_after) ||
                  (return_argc > 1 &&
                   !cmdl_ins(cmd, tmp_argv[3], insert_after + 1))) {
                fclose(fp);
                return CMDL_FILE_NOMEM;
              }
              if (return_argc > 1)
                cmdl_mark_param(cmd, insert_after + 1);
              insert_after += return_argc > 1 ? 2 : 1;
            }
          }
        }
      }
    }
    fclose(fp);
    return CMDL_FILE_READ;
  }
  return CMDL_FILE_MISSING;
}

/* Get home directory, '.' if unset or empty */
/* example: /home/smith */
const char *hts_gethome(void) {
  const char *home = getenv("HOME");

  /* An empty $HOME would expand ~/foo into the absolute /foo */
  return strnotempty(home) ? home : ".";
}

/* Convert ~/foo into /home/smith/foo (~user/ left alone: no getpwnam here) */
void expand_home(String * str) {
  if (StringNotEmpty(*str) && StringSub(*str, 0) == '~' &&
      (StringLength(*str) == 1 || StringSub(*str, 1) == '/')) {
    char BIGSTK tempo[HTS_URLMAXSIZE * 2];
    const char *const home = hts_gethome();
    const size_t homelen = strlen(home);
    const size_t taillen = StringLength(*str) - 1;

    /* Leave untouched rather than abort() in strcatbuff on a huge $HOME */
    if (taillen < sizeof(tempo) && homelen < sizeof(tempo) - taillen) {
      strcpybuff(tempo, home);
      strcatbuff(tempo, StringBuff(*str) + 1);
      StringCopy(*str, tempo);
    }
  }
}
