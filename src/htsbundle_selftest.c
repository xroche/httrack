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
/* File: htsbundle_selftest.c subroutines:                      */
/*       self-tests for the login bundles                       */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"

#include "htsbundle.h"
#include "htsthread.h"

/* -#test=bundlecut <url>: the bundle a start URL names, and the URL left. */
static int st_bundlecut(httrackp *opt, int argc, char **argv) {
  static const char nodir[] = "/nonexistent-bundlecut/";
  char url[HTS_URLMAXSIZE * 2];
  char err[1024];
  const char *why;

  if (argc != 1 || !hts_buf_try_cpy(HTS_BUF(url), argv[0])) {
    fprintf(stderr, "bundlecut: takes <url>\n");
    return 1;
  }
  hts_bundle_free(opt);
  why = hts_bundle_take(opt, url);
  if (why != NULL) {
    printf("bad: %s\n", why);
  } else if (opt->bundle_state == NULL) {
    printf("none\n");
  } else {
    /* the name shows in the file a load from a missing folder cannot open */
    StringCopy(opt->bundle_dir, nodir);
    assertf(!hts_bundle_load_all(opt, NULL, HTS_BUF(err)) &&
            strncmp(err, nodir, sizeof(nodir) - 1) == 0 &&
            strstr(err, ".hts: ") != NULL);
    printf("%.*s %s\n",
           (int) (strstr(err, ".hts: ") - err) - (int) (sizeof(nodir) - 1),
           err + sizeof(nodir) - 1, url);
    StringCopy(opt->bundle_dir, "");
    hts_bundle_free(opt);
  }
  return 0;
}

/* Print err with each "<dir>/" cut to "/", since the folder is the caller's. */
static void print_without_dir(const char *err, const char *dir) {
  const size_t dlen = strlen(dir);
  const char *p = err;
  const char *at;

  while ((at = strstr(p, dir)) != NULL) {
    const hts_boolean whole = at[dlen] == '/' || at[dlen] == '\\';

    printf("%.*s", (int) (at - p) + (whole ? 0 : (int) dlen), p);
    p = at + dlen;
  }
  printf("%s\n", p);
}

/* -#test=bundle <dir> <url>... [host:<adr>]... [hide:<text>]... [jar:<file>]
   [twice] [b0]: load the bundles the URLs name from dir over the jar file,
   twice when asked, with cookies off for b0, then print their url lines, the
   jar, the UA and headers each adr gets, and each text as the logs show it. */
static int st_bundle(httrackp *opt, int argc, char **argv) {
  FILE *const log = opt->log;
  t_cookie *const prev = opt->cookie;
  t_cookie *jar = calloct(1, sizeof(t_cookie));
  const char *jar_file = NULL;
  int loads = 1;
  char err[1024];
  const char *url;
  char *rec;
  int i;

  if (argc < 2 || jar == NULL) {
    fprintf(stderr, "bundle: takes <dir> <url>... [host:<adr>]... "
                    "[hide:<text>]... [jar:<file>] [twice] [b0]\n");
    freet(jar);
    return 1;
  }
  jar->max_len = COOKIE_MAX_JAR; /* httpmirror's */
  opt->log = stderr;    /* warnings stay out of the graded output */
  opt->cookie = jar;
  hts_bundle_free(opt);
  StringCopy(opt->bundle_dir, argv[0]);
  for (i = 1; i < argc; i++) {
    char buff[HTS_URLMAXSIZE * 2];

    if (strncmp(argv[i], "jar:", 4) == 0) {
      jar_file = argv[i] + 4;
      (void) cookie_load(opt, jar, "", jar_file);
    } else if (strcmp(argv[i], "twice") == 0) {
      loads = 2;
    } else if (strcmp(argv[i], "b0") == 0) {
      opt->cookie = NULL;
    } else if (strncmp(argv[i], "host:", 5) != 0 &&
               strncmp(argv[i], "hide:", 5) != 0 &&
               hts_buf_try_cpy(HTS_BUF(buff), argv[i])) {
      assertf(hts_bundle_take(opt, buff) == NULL);
    }
  }
  for (i = 0; i < loads; i++) {
    if (!hts_bundle_load_all(opt, jar_file, HTS_BUF(err))) {
      printf("refused: ");
      print_without_dir(err, argv[0]);
      goto done;
    }
  }
  for (i = 0; (url = hts_bundle_url(opt, i)) != NULL; i++)
    printf("url %s\n", url);
  for (rec = jar->data; *rec != '\0'; rec = cookie_nextfield(rec)) {
    char dom[8192], cname[8192], value[8192];

    printf("cookie %s %s=%s\n", cookie_get(dom, sizeof(dom), rec, 0),
           cookie_get(cname, sizeof(cname), rec, 5),
           cookie_get(value, sizeof(value), rec, 6));
  }
  for (i = 1; i < argc; i++) {
    if (strncmp(argv[i], "host:", 5) == 0) {
      htsrequest req;
      const char *p;

      memset(&req, 0, sizeof(req));
      req.user_agent = req.headers = "global";
      hts_bundle_identity(opt, argv[i] + 5, &req);
      printf("%s ua=%s headers=", argv[i] + 5, req.user_agent);
      /* one line per host, so the block's line ends print as '|' */
      for (p = req.headers; *p != '\0'; p++) {
        if (*p != '\r')
          putchar(*p == '\n' ? '|' : *p);
      }
      putchar('\n');
    } else if (strncmp(argv[i], "hide:", 5) == 0) {
      char shown[HTS_URLMAXSIZE * 2];

      (void) strclipbuff(shown, sizeof(shown), argv[i] + 5);
      hts_hide_secrets(opt, shown, sizeof(shown));
      printf("hide %s\n", shown);
    }
  }
done:
  hts_bundle_free(opt);
  StringCopy(opt->bundle_dir, "");
  opt->cookie = prev;
  opt->log = log;
  freet(jar);
  return 0;
}

/* -#test=regdomain <host>...: each host's registrable domain, or "none". */
static int st_regdomain(httrackp *opt, int argc, char **argv) {
  int i;

  for (i = 0; i < argc; i++) {
    char reg[256];

    printf("%s %s\n", argv[i],
           hts_registrable_domain(argv[i], reg, sizeof(reg)) ? reg : "none");
  }
  return 0;
}

/* -#test=bundlescope <cookie domain> <url>...: "keep" when a bundle naming the
   URLs keeps a cookie set for the domain, else "drop". */
static int st_bundlescope(httrackp *opt, int argc, char **argv) {
  if (argc < 1) {
    fprintf(stderr, "bundlescope: takes <cookie domain> <url>...\n");
    return 1;
  }
  printf("%s\n", hts_bundle_cookie_in_scope((const char *const *) &argv[1],
                                            (size_t) (argc - 1), argv[0])
                     ? "keep"
                     : "drop");
  return 0;
}

/* -#test=bundlenames <urls> [<list file>]: the count and the bundle names the
   addresses use, or "refused: <why>". */
static int st_bundlenames(httrackp *opt, int argc, char **argv) {
  char *stale[1] = {NULL};
  char **names;
  char error[64];
  int n;
  int i;

  if (argc < 1 || argc > 2) {
    fprintf(stderr, "bundlenames: takes <urls> [<list file>]\n");
    return 1;
  }
  /* so a failure must reset them */
  names = stale;
  strcpybuff(error, "stale");
  n = hts_bundle_names_in_use_checked(argv[0], argc == 2 ? argv[1] : NULL,
                                      &names, error, sizeof(error));
  if (n < 0) {
    assertf(names == NULL);
    printf("refused: %s\n", error);
    return 0;
  }
  assertf(names[n] == NULL);
  printf("%d:", n);
  for (i = 0; i < n; i++)
    printf(" %s", names[i]);
  printf("\n");
  hts_bundle_names_free(names);
  return 0;
}

/* Calls the deprecated form on purpose. */
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
/* Each form's result for paste under flags, "checked/legacy", then the last
   name or error. */
static void bundlechecked_paste(const char *paste, unsigned int flags) {
  const hts_boolean dry = (flags & HTS_PASTE_DRY_RUN) != 0;
  hts_paste_result res, prev;
  hts_boolean ok = HTS_FALSE;
  int i;

  for (i = 0; i < 6; i++) {

    res.size = sizeof(res);
    switch (i) {
    case 0:
      ok = hts_bundle_from_paste_checked(paste, NULL, NULL, NULL, dry, &res);
      break;
    case 1:
      ok = hts_bundle_from_paste(paste, NULL, NULL, NULL, dry, &res);
      break;
    case 2:
      ok = hts_bundle_from_paste_flags_checked(paste, NULL, NULL, NULL, flags,
                                               &res);
      break;
    case 3:
      ok = hts_bundle_from_paste_flags(paste, NULL, NULL, NULL, flags, &res);
      break;
    case 4:
      ok = hts_bundle_from_paste_hosts_checked(paste, NULL, NULL, NULL, NULL,
                                               flags, &res);
      break;
    default:
      ok = hts_bundle_from_paste_hosts(paste, NULL, NULL, NULL, NULL, flags,
                                       &res);
      break;
    }
    printf("%s%d", i % 2 == 0 ? " " : "/", ok);
    if (i % 2 == 0)
      prev = res;
    else if (strcmp(res.name, prev.name) != 0 ||
             strcmp(res.url, prev.url) != 0 ||
             strcmp(res.error, prev.error) != 0 || res.cookies != prev.cookies)
      printf("(result differs)");
  }
  printf(" %s", ok ? res.name : res.error);
}

/* -#test=bundlechecked: each _checked form and its deprecated twin agree, on a
   refusal and on an accepted dry run. */
static int st_bundlechecked(httrackp *opt, int argc, char **argv) {
  static const char paste[] = "curl 'https://www.shop.example/' -b 'SID=1'";
  char **names = NULL;
  int n;

  printf("refused:");
  bundlechecked_paste("", HTS_PASTE_DRY_RUN);
  printf("\naccepted:");
  bundlechecked_paste(paste, HTS_PASTE_DRY_RUN);
  printf("\nnames:");
  n = hts_bundle_names_in_use_checked("-V", NULL, &names, NULL, 0);
  printf(" %d/%d", n, hts_bundle_names_in_use("-V", NULL, &names, NULL, 0));
  n = hts_bundle_names_in_use_checked("http://a/#httrack-bundle=shop", NULL,
                                      &names, NULL, 0);
  hts_bundle_names_free(names);
  printf(" %d/%d\n", n,
         hts_bundle_names_in_use("http://a/#httrack-bundle=shop", NULL, &names,
                                 NULL, 0));
  hts_bundle_names_free(names);
  return 0;
}
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

/* -#test=bundlename <name>: "ok", or why the name is refused. */
static int st_bundlename(httrackp *opt, int argc, char **argv) {
  const char *why;

  if (argc != 1) {
    fprintf(stderr, "bundlename: takes <name>\n");
    return 1;
  }
  why = hts_bundle_name_refusal(argv[0]);
  printf("%s\n", why != NULL ? why : "ok");
  return 0;
}

/* hts_bundle_write() with nheaders lines of headers. */
static hts_boolean paste_write(const char *paste, const char *folder,
                               const char *agent, const char *url,
                               const char *hosts, unsigned int flags,
                               const char *const *headers, size_t nheaders,
                               hts_paste_result *res) {
  const hts_bundle_args args = {.size = sizeof(hts_bundle_args),
                                .paste = paste,
                                .folder = folder,
                                .agent = agent,
                                .url = url,
                                .hosts = hosts,
                                .flags = flags,
                                .headers = headers,
                                .nheaders = nheaders};

  return hts_bundle_write(&args, res);
}

/* Decode the \r, \n and \\ escapes of s in place. */
static void paste_unescape(char *s) {
  char *d = s;

  for (; *s != '\0'; s++) {
    if (*s == '\\' && (s[1] == 'r' || s[1] == 'n' || s[1] == '\\')) {
      s++;
      *d++ = *s == 'r' ? '\r' : *s == 'n' ? '\n' : '\\';
    } else {
      *d++ = *s;
    }
  }
  *d = '\0';
}

/* -#test=paste <dir> <file> [agent:<ua>] [url:<url>] [hosts:<list>] [dry]
   [keep] [header:<line>]...: turn the paste held in file into a bundle in dir,
   and print what came back. keep passes HTS_PASTE_KEEP_EMPTY. A header line
   goes through hts_bundle_write(), with \r and \n decoded. */
static int st_paste(httrackp *opt, int argc, char **argv) {
  const char *agent = NULL, *url = NULL, *hosts = NULL;
  hts_boolean dry = HTS_FALSE, keep = HTS_FALSE;
  unsigned int flags;
  const char *headers[16];
  size_t nheaders = 0;
  hts_paste_result *res = calloct(1, sizeof(*res));
  String paste = STRING_EMPTY;
  char *file = NULL;
  LLint filesize = 0;
  int i;

  if (res != NULL)
    res->size = sizeof(*res);
  if (argc >= 2)
    file = readfile2_utf8(argv[1], &filesize);
  if (file == NULL || res == NULL) {
    fprintf(stderr, "paste: takes <dir> <file> [agent:<ua>] [url:<url>] "
                    "[hosts:<list>] "
                    "[dry] [keep] [header:<line>]...\n");
    freet(file);
    freet(res);
    return 1;
  }
  StringMemcat(paste, file, (size_t) filesize);
  freet(file);
  for (i = 2; i < argc; i++) {
    if (strncmp(argv[i], "agent:", 6) == 0)
      agent = argv[i] + 6;
    else if (strncmp(argv[i], "url:", 4) == 0)
      url = argv[i] + 4;
    else if (strncmp(argv[i], "hosts:", 6) == 0)
      hosts = argv[i] + 6;
    else if (strcmp(argv[i], "dry") == 0)
      dry = HTS_TRUE;
    else if (strcmp(argv[i], "keep") == 0)
      keep = HTS_TRUE;
    else if (strncmp(argv[i], "header:", 7) == 0 &&
             nheaders < sizeof(headers) / sizeof(headers[0])) {
      paste_unescape(argv[i] + 7);
      headers[nheaders++] = argv[i] + 7;
    }
  }
  if (!StringNotEmpty(paste))
    StringCat(paste, "");
  flags = (keep ? HTS_PASTE_KEEP_EMPTY : 0) | (dry ? HTS_PASTE_DRY_RUN : 0);
  if (strlen(StringBuff(paste)) != StringLength(paste)) {
    printf("refused: the file holds a NUL\n");
  } else if (!(nheaders != 0
                   ? paste_write(StringBuff(paste), argv[0], agent, url, hosts,
                                 flags, headers, nheaders, res)
               : hosts != NULL ? hts_bundle_from_paste_hosts_checked(
                                     StringBuff(paste), argv[0], agent, url,
                                     hosts, flags, res)
               : keep
                   ? hts_bundle_from_paste_flags_checked(
                         StringBuff(paste), argv[0], agent, url, flags, res)
                   : hts_bundle_from_paste_checked(StringBuff(paste), argv[0],
                                                   agent, url, dry, res))) {
    assertf(res->name[0] == '\0' && res->url[0] == '\0' &&
            res->agent[0] == '\0' && res->hosts[0] == '\0' &&
            res->cookies == 0 && res->error[0] != '\0');
    printf("refused: %s\n", res->error);
  } else {
    assertf(res->error[0] == '\0');
    printf("name=%s cookies=%d hosts=%s\nurl=%s\nagent=%s\n", res->name,
           res->cookies, res->hosts, res->url, res->agent);
    if (hosts != NULL)
      printf("dropped=%d\n", res->dropped);
  }
  StringFree(paste);
  freet(res);
  return 0;
}

typedef struct paste_race {
  const char *dir;
  int rounds;
  volatile int failed;
  char why[HTS_PASTE_ERROR_SIZE]; /* the first failure */
} paste_race;

static void paste_race_worker(void *arg) {
  paste_race *const race = (paste_race *) arg;
  hts_paste_result res;
  int i;

  for (i = 0; i < race->rounds; i++) {
    res.size = sizeof(res);
    if (!hts_bundle_from_paste_checked("curl 'https://race.test/' -b a=1",
                                       race->dir, NULL, NULL, HTS_FALSE,
                                       &res) &&
        hts_increment_int(&race->failed) == 1)
      strcpybuff(race->why, res.error);
  }
}

/* Two threads of one process write the same bundle at once. */
static int st_pasterace(httrackp *opt, int argc, char **argv) {
  paste_race race;

  race.dir = argv[0];
  race.rounds = atoi(argv[1]);
  race.failed = 0;
  race.why[0] = '\0';
  if (hts_newthread_checked(paste_race_worker, &race) != 0 ||
      hts_newthread_checked(paste_race_worker, &race) != 0) {
    fprintf(stderr, "pasterace: cannot start a thread\n");
    return 1;
  }
  htsthread_wait_n(0);
  printf("failed=%d\n", hts_load_acquire_int(&race.failed));
  if (race.why[0] != '\0')
    printf("first: %s\n", race.why);
  return 0;
}

const struct selftest_entry selftests_bundle[] = {
    {"bundlecut", "<url>", "the login bundle a start URL names", st_bundlecut},
    {"bundle",
     "<dir> <url>... [host:<adr>]... [hide:<text>]... [jar:<file>] [twice] "
     "[b0]",
     "load login bundles and print the identity each host gets", st_bundle},
    {"regdomain", "[host]...", "the registrable domain of each host",
     st_regdomain},
    {"bundlename", "<name>", "is name a login bundle name?", st_bundlename},
    {"bundlescope", "<cookie domain> [url...]",
     "does a login bundle naming the URLs keep a cookie of that domain?",
     st_bundlescope},
    {"bundlenames", "<urls> [<list file>]",
     "the login bundle names the start addresses use", st_bundlenames},
    {"bundlechecked", "",
     "each _checked bundle form and its deprecated twin agree",
     st_bundlechecked},
    {"paste",
     "<dir> <file> [agent:<ua>] [url:<url>] [hosts:<list>] [dry] [keep] "
     "[header:<line>]...",
     "turn a pasted cURL command or cookies.txt into a login bundle", st_paste},
    {"pasterace", "<dir> <rounds>",
     "two threads write the same login bundle at once", st_pasterace},
    {NULL, NULL, NULL, NULL},
};
