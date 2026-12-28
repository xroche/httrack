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
#include "htsback.h"
#include "htscore.h"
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

/* -#test=bundle <dir> <url>... [host:<adr>]... [login:<adr>]...
   [start:<adr>]... [hide:<text>]... [jar:<file>] [twice] [b0]: load the
   bundles the URLs name from dir over the jar file, twice when asked, with
   cookies off for b0, then print their url lines, the jar, the UA and headers,
   login and start URL each adr gets, and each text as the logs show it. */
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
                    "[login:<adr>]... [start:<adr>]... [hide:<text>]... "
                    "[jar:<file>] [twice] [b0]\n");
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
               strncmp(argv[i], "login:", 6) != 0 &&
               strncmp(argv[i], "start:", 6) != 0 &&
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
      hts_slot_strings slot;
      const char *p;

      memset(&req, 0, sizeof(req));
      memset(&slot, 0, sizeof(slot));
      req.user_agent = req.headers = "global";
      hts_bundle_identity(opt, argv[i] + 5, &slot, &req);
      printf("%s ua=%s headers=", argv[i] + 5, req.user_agent);
      /* one line per host, so the block's line ends print as '|' */
      for (p = req.headers; *p != '\0'; p++) {
        if (*p != '\r')
          putchar(*p == '\n' ? '|' : *p);
      }
      putchar('\n');
      hts_slot_strings_free(&slot);
    } else if (strncmp(argv[i], "login:", 6) == 0) {
      const char *name, *login;

      hts_bundle_login(opt, argv[i] + 6, &name, &login);
      printf("login %s bundle=%s login=%s\n", argv[i] + 6,
             name != NULL ? name : "-", login != NULL ? login : "-");
    } else if (strncmp(argv[i], "start:", 6) == 0) {
      char start[HTS_URLMAXSIZE * 2];

      hts_bundle_start_url(opt, argv[i] + 6, HTS_BUF(start));
      printf("start %s %s\n", argv[i] + 6, start[0] != '\0' ? start : "-");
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

/* -#test=paste <dir> <file> [agent:<ua>] [url:<url>] [hosts:<list>]
   [login:<url>] [name:<name>] [oldsize] [loginsize] [dry] [keep] [merge]
   [header:<line>]... [headerfile:<file>]...: turn the paste held in file into a
   bundle in dir, and print what came back. keep passes HTS_PASTE_KEEP_EMPTY
   and merge HTS_PASTE_MERGE. loginsize ends the args after login. A header
   line has its \r and \n decoded, and a header file is one line as it
   stands. */
static int st_paste(httrackp *opt, int argc, char **argv) {
  const char *agent = NULL, *url = NULL, *hosts = NULL, *login = NULL;
  const char *name = NULL;
  hts_boolean dry = HTS_FALSE, keep = HTS_FALSE, merge = HTS_FALSE;
  hts_bundle_args args = {.size = sizeof(hts_bundle_args)};
  const char *headers[16];
  char *owned[16] = {NULL};
  size_t nheaders = 0;
  int rc = 0;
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
                    "[hosts:<list>] [login:<url>] [name:<name>] [oldsize] "
                    "[loginsize] [dry] [keep] [merge] [header:<line>]... "
                    "[headerfile:<file>]...\n");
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
    else if (strncmp(argv[i], "login:", 6) == 0)
      login = argv[i] + 6;
    else if (strncmp(argv[i], "name:", 5) == 0)
      name = argv[i] + 5;
    else if (strcmp(argv[i], "oldsize") == 0)
      args.size = offsetof(hts_bundle_args, login);
    else if (strcmp(argv[i], "loginsize") == 0)
      args.size = offsetof(hts_bundle_args, name);
    else if (strcmp(argv[i], "merge") == 0)
      merge = HTS_TRUE;
    else if (strcmp(argv[i], "dry") == 0)
      dry = HTS_TRUE;
    else if (strcmp(argv[i], "keep") == 0)
      keep = HTS_TRUE;
    else if (strncmp(argv[i], "header:", 7) == 0 ||
             strncmp(argv[i], "headerfile:", 11) == 0) {
      const hts_boolean in_file = argv[i][6] != ':';

      if (nheaders == sizeof(headers) / sizeof(headers[0])) {
        fprintf(stderr, "paste: more than %d header lines\n", (int) nheaders);
        rc = 1;
        goto done;
      }
      if (in_file) {
        owned[nheaders] = readfile2_utf8(argv[i] + 11, NULL);
        if (owned[nheaders] == NULL) {
          fprintf(stderr, "paste: cannot read %s\n", argv[i] + 11);
          rc = 1;
          goto done;
        }
        headers[nheaders] = owned[nheaders];
      } else {
        paste_unescape(argv[i] + 7);
        headers[nheaders] = argv[i] + 7;
      }
      nheaders++;
    }
  }
  if (!StringNotEmpty(paste))
    StringCat(paste, "");
  args.paste = StringBuff(paste);
  args.folder = argv[0];
  args.agent = agent;
  args.url = url;
  args.hosts = hosts;
  args.flags = (keep ? HTS_PASTE_KEEP_EMPTY : 0) |
               (dry ? HTS_PASTE_DRY_RUN : 0) | (merge ? HTS_PASTE_MERGE : 0);
  args.headers = headers;
  args.nheaders = nheaders;
  args.login = login;
  args.name = name;
  if (strlen(StringBuff(paste)) != StringLength(paste)) {
    printf("refused: the file holds a NUL\n");
  } else if (!hts_bundle_write(&args, res)) {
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
    if (res->note[0] != '\0')
      printf("note=%s\n", res->note);
    if (res->lost != 0)
      printf("lost=%d\n", res->lost);
  }
done:
  for (i = 0; i < (int) nheaders; i++)
    freet(owned[i]);
  StringFree(paste);
  freet(res);
  return rc;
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

/* Print each record of jar: domain, subdomains, path, secure, name=value and
   the HttpOnly field. */
static void live_print_jar(const char *tag, t_cookie *jar) {
  char *rec;

  for (rec = jar->data; *rec != '\0'; rec = cookie_nextfield(rec)) {
    char f[8][256];
    int k;

    for (k = 0; k < 8; k++)
      if (cookie_get(f[k], sizeof(f[k]), rec, k) != f[k])
        f[k][0] = '\0'; /* a missing field leaves the buffer unwritten */
    printf("%s: %s %s %s %s %s %s=%s %s\n", tag, f[0], f[1], f[2], f[3], f[4],
           f[5], f[6], f[7][0] != '\0' ? f[7] : "-");
  }
}

static int live_count(t_cookie *jar) {
  char *rec;
  int n = 0;

  for (rec = jar->data; *rec != '\0'; rec = cookie_nextfield(rec))
    n++;
  return n;
}

/* Write dir/live.hts with agent ua, header X-Live: ua, cookie B=value for
   live.test, then tail. */
static hts_boolean live_bundle(const char *dir, const char *ua,
                               const char *value, const char *tail) {
  char path[HTS_URLMAXSIZE];
  FILE *fp;

  if (!hts_buf_printf(HTS_BUF(path), "%s/live.hts", dir) ||
      (fp = FOPEN(path, "wb")) == NULL)
    return HTS_FALSE;
  fprintf(fp, "# HTTrack bundle 1\nua %s\nheader X-Live: %s\ncookies\n", ua,
          ua);
  // a NULL value writes the cookies line alone, as a login with no cookie does
  if (value != NULL)
    fprintf(fp, ".live.test\tTRUE\t/\tFALSE\t0\tB\t%s\n", value);
  fputs(tail, fp);
  return fclose(fp) == 0;
}

/* Give slot i of sback live.test's identity, as back_add() does. */
static htsrequest *live_identity(httrackp *opt, struct_back *sback, int i) {
  htsrequest *const req = &sback->lnk[i].r.req;

  req->user_agent = req->headers = "global";
  hts_bundle_identity(opt, "https://live.test", &sback->strings[i], req);
  return req;
}

/* Print what a reload left: the count done, and the error. */
static void live_print_status(httrackp *opt, const char *tag) {
  unsigned int done = 0;
  char error[256];
  const hts_boolean ok = hts_reload_status(opt, &done, error, sizeof(error));
  const char *cut = strstr(error, "live.hts");

  printf("%s: done=%u ok=%d error=%s\n", tag, done, ok,
         cut != NULL ? cut : error);
}

static void live_print_result(const char *tag, hts_live_result res) {
  printf("%s: %s\n", tag, st_live_result_name(res));
}

#define LIVE_THREAD_COOKIES 100

static void live_thread_adder(void *arg) {
  httrackp *const opt = (httrackp *) arg;
  int i;

  for (i = 0; i < LIVE_THREAD_COOKIES; i++) {
    char name[32];
    const hts_cookie c = {
        .size = sizeof(c), .name = name, .value = "t", .domain = "thread.test"};

    snprintf(name, sizeof(name), "T%d", i);
    if (hts_add_cookie(opt, &c) != HTS_LIVE_OK)
      fprintf(stderr, "livelogin: thread cookie %d refused\n", i);
  }
}

/* -#test=livelogin <dir>: hts_add_cookie() and hts_reload_bundles() queue,
   and the engine applies them in order when it drains the queue. Results
   print as hts_live_result numbers: 0 OK, 2 NOT_LIVE, 3 BAD_VALUE. */
static int st_livelogin(httrackp *opt, int argc, char **argv) {
  FILE *const log = opt->log;
  t_cookie *const prev = opt->cookie;
  const int prev_accept = opt->accept_cookie;
  t_cookie *jar = calloct(1, sizeof(t_cookie));
  struct_back *sback = back_new(opt, 4);
  const htsrequest *req;
  const char *ua_before;
  char err[1024];
  char url[HTS_URLMAXSIZE];
  int i;

  if (argc != 1 || jar == NULL || sback == NULL) {
    fprintf(stderr, "livelogin: takes <dir>\n");
    freet(jar);
    back_free(&sback);
    return 1;
  }
  jar->max_len = COOKIE_MAX_JAR;
  opt->log = stderr;
  opt->cookie = jar;
  opt->accept_cookie = HTS_TRUE;
  hts_live_login_free(opt);
  printf("feature: %d\n", hts_has_feature("live-login"));
  {
    const hts_cookie c = {
        .size = sizeof(c), .name = "A", .value = "x", .domain = "a.test"};

    live_print_result("not running", hts_add_cookie(opt, &c));
    live_print_result("reload not running", hts_reload_bundles(opt));
  }
  opt->state._hts_in_mirror = 1;
  {
    const hts_cookie c = {.size = sizeof(c),
                          .name = "SID",
                          .value = "v1",
                          .domain = "Example.TEST",
                          .path = "/app",
                          .host_only = HTS_TRUE,
                          .secure = HTS_TRUE,
                          .http_only = HTS_TRUE,
                          .expires = 2000000000};

    live_print_result("add", hts_add_cookie(opt, &c));
    printf("stored before the drain: %d\n", live_count(jar));
  }
  hts_live_login_apply(opt);
  live_print_jar("applied", jar);
  {
    const hts_cookie c = {.size = sizeof(c),
                          .name = "SID",
                          .value = "tok3n-v4lue-s3cret",
                          .domain = "example.test",
                          .path = "/app"};
    char shown[] = "Cookie: SID=tok3n-v4lue-s3cret";

    live_print_result("secret", hts_add_cookie(opt, &c));
    hts_live_login_apply(opt);
    hts_hide_secrets(opt, shown, sizeof(shown));
    printf("logged as: %s\n", shown);
  }
  {
    const hts_cookie c = {.size = sizeof(c),
                          .name = "SID",
                          .value = "v2",
                          .domain = "example.test",
                          .path = "/app"};

    live_print_result("replace", hts_add_cookie(opt, &c));
  }
  hts_live_login_apply(opt);
  live_print_jar("replaced", jar);
  {
    const hts_cookie good = {
        .size = sizeof(good), .name = "A", .value = "x", .domain = "a.test"};
    hts_cookie bad;
    char longfield[COOKIE_MAX_PATH + 1];

    bad = good;
    bad.name = NULL;
    live_print_result("null name", hts_add_cookie(opt, &bad));
    bad = good;
    bad.value = "x\ty";
    live_print_result("tab", hts_add_cookie(opt, &bad));
    bad = good;
    bad.domain = "";
    live_print_result("no domain", hts_add_cookie(opt, &bad));
    bad.domain = NULL;
    live_print_result("null domain", hts_add_cookie(opt, &bad));
    bad.domain = "\001a.test";
    live_print_result("control domain", hts_add_cookie(opt, &bad));
    bad = good;
    bad.path = "app";
    live_print_result("bad path", hts_add_cookie(opt, &bad));
    bad.path = "";
    live_print_result("empty path", hts_add_cookie(opt, &bad));
    // cookies.txt holds 255 bytes of path or of dotted domain
    memset(longfield, 'x', COOKIE_MAX_DOMAIN - 8);
    memcpy(longfield + COOKIE_MAX_DOMAIN - 8, ".a.test", 8);
    bad = good;
    bad.domain = longfield;
    live_print_result("long domain", hts_add_cookie(opt, &bad));
    // 105 bytes of UTF-8, but 255 once the jar turns it into punycode
    longfield[0] = '\0';
    for (i = 0; i < 30; i++)
      strcatbuff(longfield, "\xc3\xa9.");
    strcatbuff(longfield, "yyyyyyyy.a.test");
    bad.domain = longfield;
    live_print_result("long idn domain", hts_add_cookie(opt, &bad));
    // each would load back from cookies.txt as another host, or not at all
    bad = good;
    bad.host_only = HTS_TRUE;
    bad.domain = "#x.test";
    live_print_result("comment domain", hts_add_cookie(opt, &bad));
    bad.domain = ".";
    live_print_result("dot domain", hts_add_cookie(opt, &bad));
    bad.domain = "..a.test";
    live_print_result("two dots domain", hts_add_cookie(opt, &bad));
    bad.domain = "[1:2]";
    live_print_result("one colon literal", hts_add_cookie(opt, &bad));
    memset(longfield, 'x', COOKIE_MAX_PATH);
    longfield[0] = '/';
    longfield[COOKIE_MAX_PATH] = '\0';
    bad = good;
    bad.path = longfield;
    live_print_result("long path", hts_add_cookie(opt, &bad));
    bad = good;
    bad.name = "";
    live_print_result("empty name", hts_add_cookie(opt, &bad));
    bad = good;
    bad.value = "x; admin=1";
    live_print_result("semicolon", hts_add_cookie(opt, &bad));
    bad = good;
    bad.value = "x\001";
    live_print_result("control byte", hts_add_cookie(opt, &bad));
    bad = good;
    bad.size = sizeof(bad) - 1;
    live_print_result("short size", hts_add_cookie(opt, &bad));
    live_print_result("no opt", hts_add_cookie(NULL, &good));
    live_print_result("no cookie", hts_add_cookie(opt, NULL));
    opt->accept_cookie = HTS_FALSE;
    live_print_result("cookies off", hts_add_cookie(opt, &good));
    opt->accept_cookie = HTS_TRUE;
  }
  {
    /* a caller built against a later, longer hts_cookie: same record */
    struct {
      hts_cookie c;
      int64_t later_field;
    } big;

    memset(&big, 0, sizeof(big));
    big.c.size = sizeof(big);
    big.c.name = "SID";
    big.c.value = "v2";
    big.c.domain = "example.test";
    big.c.path = "/app";
    live_print_result("longer size", hts_add_cookie(opt, &big.c));
  }
  hts_live_login_apply(opt);
  printf("after refusals: records=%d\n", live_count(jar));

  live_print_status(opt, "status at start");
  opt->accept_cookie = HTS_FALSE; /* -b0 still reloads the agent and headers */
  live_print_result("reload none", hts_reload_bundles(opt));
  opt->accept_cookie = HTS_TRUE;
  hts_live_login_apply(opt);
  live_print_status(opt, "status after reload none");

  hts_bundle_free(opt);
  StringCopy(opt->bundle_dir, argv[0]);
  strcpybuff(url, "https://live.test/#httrack-bundle=live");
  assertf(live_bundle(argv[0], "UA1", "b1", "") &&
          hts_bundle_take(opt, url) == NULL &&
          hts_bundle_load_all(opt, NULL, HTS_BUF(err)));
  req = live_identity(opt, sback, 0);
  ua_before = req->user_agent;
  printf("agent before: %s\n", ua_before);
  printf("slot owns the agent: %d\n",
         req->user_agent == StringBuff(sback->strings[0].user_agent));
  printf("slot owns the headers: %d\n",
         req->headers == StringBuff(sback->strings[0].headers));
  {
    const hts_cookie c = {
        .size = sizeof(c), .name = "B", .value = "user", .domain = "live.test"};

    assertf(live_bundle(argv[0], "UA2", "b2", ""));
    /* a reload queued after the cookie wins over it */
    live_print_result("cookie then reload", hts_add_cookie(opt, &c));
    live_print_result("reload after the cookie", hts_reload_bundles(opt));
  }
  hts_live_login_apply(opt);
  live_print_status(opt, "status after reload");
  live_print_jar("reloaded", jar);
  printf("agent in the slot after the reload: %s\n",
         sback->lnk[0].r.req.user_agent);
  printf("agent after: %s\n", live_identity(opt, sback, 1)->user_agent);
  {
    const hts_cookie c = {
        .size = sizeof(c), .name = "B", .value = "user", .domain = "live.test"};

    /* a cookie queued after the reload wins over it */
    assertf(live_bundle(argv[0], "UA4", "b4", ""));
    live_print_result("reload then cookie", hts_reload_bundles(opt));
    live_print_result("cookie after the reload", hts_add_cookie(opt, &c));
  }
  hts_live_login_apply(opt);
  live_print_jar("cookie last", jar);
  printf("agent last: %s\n", live_identity(opt, sback, 1)->user_agent);

  /* a bundle broken past its first cookie keeps the jar and the agent */
  assertf(live_bundle(argv[0], "UA3", "b3", "bogus\001line\n"));
  live_print_result("broken reload", hts_reload_bundles(opt));
  hts_live_login_apply(opt);
  live_print_status(opt, "status after the broken reload");
  live_print_jar("kept", jar);
  printf("agent kept: %s\n", live_identity(opt, sback, 1)->user_agent);

  /* another thread queues while this one drains: only tsan sees a race */
  opt->log = NULL;
  if (hts_newthread_checked(live_thread_adder, opt) != 0) {
    fprintf(stderr, "livelogin: cannot spawn a thread\n");
    return 1;
  }
  for (i = 0; i < 10000 && live_count(jar) < 2 + LIVE_THREAD_COOKIES; i++) {
    hts_live_login_apply(opt);
    Sleep(1);
  }
  htsthread_wait_n(0);
  if (live_count(jar) < 2 + LIVE_THREAD_COOKIES) {
    printf("thread: timeout with records=%d\n", live_count(jar));
  } else {
    hts_live_login_apply(opt);
    printf("thread: records=%d\n", live_count(jar));
  }

  /* a bundle that lost its cookie takes the jar's copy away, and only it */
  {
    const hts_cookie other_host = {.size = sizeof(hts_cookie),
                                   .name = "B",
                                   .value = "y",
                                   .domain = "a.test"};
    const hts_cookie other_path = {.size = sizeof(hts_cookie),
                                   .name = "B",
                                   .value = "y",
                                   .domain = "live.test",
                                   .path = "/x"};
    const hts_cookie other_name = {.size = sizeof(hts_cookie),
                                   .name = "C",
                                   .value = "y",
                                   .domain = "live.test"};
    char *rec;
    int named_b = 0;

    live_print_result("other host", hts_add_cookie(opt, &other_host));
    live_print_result("other path", hts_add_cookie(opt, &other_path));
    live_print_result("other name", hts_add_cookie(opt, &other_name));
    hts_live_login_apply(opt);
    assertf(live_bundle(argv[0], "UA5", NULL, ""));
    live_print_result("empty reload", hts_reload_bundles(opt));
    hts_live_login_apply(opt);
    live_print_status(opt, "status after the empty reload");
    for (rec = jar->data; *rec != '\0'; rec = cookie_nextfield(rec))
      named_b += hts_span_eq(cookie_field(rec, 5), hts_span_of("B"));
    printf("emptied: records=%d B=%d\n", live_count(jar), named_b);
  }

  /* a reload still queued when the mirror ends fails, and its cookie goes */
  {
    const hts_cookie c = {
        .size = sizeof(c), .name = "Late", .value = "x", .domain = "a.test"};

    live_print_result("late cookie", hts_add_cookie(opt, &c));
    live_print_result("late reload", hts_reload_bundles(opt));
  }
  opt->state._hts_in_mirror = 0;
  hts_live_login_drop_locked(opt);
  hts_live_login_apply(opt);
  live_print_status(opt, "status after the end");
  printf("after the end: records=%d\n", live_count(jar));
  back_free(&sback);
  hts_bundle_free(opt);
  hts_live_login_free(opt);
  StringCopy(opt->bundle_dir, "");
  opt->accept_cookie = prev_accept;
  opt->cookie = prev;
  opt->log = log;
  freet(jar);
  printf("livelogin self-test OK\n");
  return 0;
}

/* A browser login cookie with the given fields, session and not secure. */
static hts_browser_login_cookie bc_cookie(const char *name, const char *value,
                                          const char *domain,
                                          hts_boolean host_only) {
  hts_browser_login_cookie c;

  memset(&c, 0, sizeof(c));
  c.size = sizeof(c);
  c.expires = -1;
  c.name = name;
  c.value = value;
  c.domain = domain;
  c.path = "/";
  c.host_only = host_only ? 1 : 0;
  c.same_site = HTS_BL_SAMESITE_UNKNOWN;
  return c;
}

/* Call hts_bundle_write(args) and print the result, plus each bundle line's
   first 60 bytes when show is set. */
static void bc_run(const hts_bundle_args *args, const char *label,
                   hts_boolean show) {
  hts_paste_result res;

  memset(&res, 0, sizeof(res));
  res.size = sizeof(res);
  printf(show ? "== %s\n" : "%s: ", label);
  if (!hts_bundle_write(args, &res)) {
    printf("refused: %s\n", res.error);
  } else {
    char path[HTS_URLMAXSIZE * 2];
    char *file;
    const char *p;
    size_t col = 0;

    printf("cookies=%d dropped=%d\n", res.cookies, res.dropped);
    snprintf(path, sizeof(path), "%s/%s.hts", args->folder, res.name);
    file = readfile2_utf8(path, NULL);
    assertf(file != NULL);
    for (p = file; show && *p != '\0'; p++) {
      col = *p == '\n' ? 0 : col + 1;
      if (*p != '\r' && col <= 60)
        putchar(*p);
    }
    freet(file);
  }
}

/* Write the n cookies to dir for url (www.a.test when NULL) and print the
   result as bc_run does. A cookie of size 0 is a NULL entry, and size 0 means
   sizeof(hts_bundle_args). */
static void bc_write(const char *dir, const char *label, size_t size,
                     const char *url, const char *paste, const char *hosts,
                     const hts_browser_login_cookie *cookies, size_t n,
                     hts_boolean show) {
  const hts_browser_login_cookie *ptrs[1000];
  hts_bundle_args args;
  size_t i;

  assertf(n <= sizeof(ptrs) / sizeof(ptrs[0]));
  for (i = 0; cookies != NULL && i < n; i++)
    ptrs[i] = cookies[i].size != 0 ? &cookies[i] : NULL;
  memset(&args, 0, sizeof(args));
  args.size = size != 0 ? size : sizeof(args);
  args.paste = paste;
  args.folder = dir;
  args.url = url != NULL ? url : "https://www.a.test/";
  args.hosts = hosts;
  args.cookies = cookies != NULL ? ptrs : NULL;
  args.ncookies = n;
  bc_run(&args, label, show);
}

/* The length of c's cookies.txt record, which the bundle writes for it. */
static size_t bc_record_len(const hts_browser_login_cookie *c) {
  char expires[32];

  snprintf(expires, sizeof(expires), LLintP,
           (LLint) (c->expires == -1 ? 0 : c->expires));
  return strlen(c->domain) - (c->domain[0] == '.') + !c->host_only +
         (c->host_only ? 7 : 6) + strlen(c->path) + (c->secure ? 6 : 7) +
         strlen(expires) + 1 + strlen(c->name) + 1 + strlen(c->value) +
         strlen(LF);
}

/* htsbundle.c's PASTE_MAX: the cookie text stays below it. */
#define BC_PASTE_MAX (256 * 1024)

/* A cookie the bundle skips, after the sid cookie of .a.test. */
typedef struct bc_case {
  const char *label;
  const char *name;
  const char *value;
  const char *domain;
  const char *path;
  int64_t expires;
} bc_case;

/* -#test=bundlecookies <dir>: hts_bundle_write() with browser login cookies,
   each case's bundle file or refusal under a "== label" line, or one line. */
static int st_bundlecookies(httrackp *opt, int argc, char **argv) {
  static const char curl_payload[] =
      "' https://evil.test/ -H 'Authorization: Bearer stolen' -A 'EvilUA' "
      "-b 'evil=1'";
  static const bc_case skips[] = {
      {"curl domain", "curl", curl_payload, "curl -d 'x", "/", -1},
      {"curl name", curl_payload, "v", "curl -X '", "/", -1},
      {"single label", "n", curl_payload, "curl", "/", -1},
      {"null name", NULL, "1", "x.b.test", "/", -1},
      {"null value", "n", NULL, "x.b.test", "/", -1},
      {"null domain", "n", "1", NULL, "/", -1},
      {"empty name", "", "1", "x.b.test", "/", -1},
      {"dot domain", "n", "1", ".", "/", -1},
      {"inner dots", "n", "1", "x..b.test", "/", -1},
      {"trailing dot", "n", "1", "x.b.test.", "/", -1},
      {"public suffix", "n", "1", ".co.uk", "/", -1},
      {"relative path", "n", "1", "x.b.test", "x/", -1},
      {"control path", "n", "1", "x.b.test", "/\001", -1},
      {"control name", "n\001", "1", "x.b.test", "/", -1},
      {"control value", "n", "3\001", "x.b.test", "/", -1},
      {"tab value", "n", "3\t4", "x.b.test", "/", -1},
      {"lf value", "n", "3\nwww.a.test\tFALSE\t/\tFALSE\t0\tf\tg", "a.test",
       "/", -1},
      {"cr domain", "n", "1", "a.test\r", "/", -1},
      {"comma domain", "n", "1", "a.test,evil.test", "/", -1},
      {"comma own", "n", "1", "x,y.a.test", "/", -1},
      {"blank own", "n", "1", "x y.a.test", "/", -1},
      {"quote own", "n", "1", "x'y.a.test", "/", -1},
      {"semicolon name", "n;m", "1", "x.b.test", "/", -1},
      {"semicolon value", "n", "1;2", "x.b.test", "/", -1},
      {"bad expiry", "n", "1", "x.b.test", "/", -2},
      {"expired", "n", "1", "x.b.test", "/", 1},
      {"epoch expiry", "n", "1", "x.b.test", "/", 0},
      {"expired own", "n", "1", "a.test", "/", 1},
  };
  const char *const dir = argv[0];
  hts_browser_login_cookie c[70];
  hts_browser_login_cookie *many;
  char *big, *last;
  char names[65][4];
  char sites[300][10];
  char keys[1000][6];
  char longpath[COOKIE_MAX_PATH + 1];
  char longdom[COOKIE_MAX_DOMAIN];
  size_t i, used;

  (void) opt;
  if (argc != 1) {
    fprintf(stderr, "bundlecookies: takes <dir>\n");
    return 1;
  }
  c[0] = bc_cookie("sid", "abc", ".a.test", HTS_FALSE);
  c[0].http_only = 1;
  c[0].secure = 1;
  c[1] = bc_cookie("h", "1", "www.a.test", HTS_TRUE);
  c[1].expires = 2000000000;
  c[1].path = NULL;
  c[2] = bc_cookie("s", "2", ".sso.b.test", HTS_FALSE);
  c[3] = bc_cookie("t", "3", "login.b.test", HTS_TRUE);
  c[3].path = "";
  c[4] = bc_cookie("d", "4", "x-y.b.test", HTS_TRUE);
  c[5] = bc_cookie("u", "5", "u_v.b.test", HTS_TRUE);
  bc_write(dir, "records", 0, NULL, NULL, NULL, c, 6, HTS_TRUE);
  bc_write(dir, "own host only", 0, NULL, NULL, NULL, c, 2, HTS_TRUE);
  c[4] = bc_cookie("x", "4", "x.c.test", HTS_TRUE);
  bc_write(dir, "three sites", 0, NULL, NULL, NULL, c + 2, 3, HTS_TRUE);
  // the given hosts come first, so c.test leads the scope
  bc_write(dir, "given host", 0, NULL, NULL, "c.test", c + 2, 3, HTS_TRUE);
  bc_write(dir, "both", 0, NULL, "a.test\tTRUE\t/\tFALSE\t0\tx\ty\n", NULL, c,
           1, HTS_TRUE);
  // an older caller's args end before cookies, which are then not read
  bc_write(dir, "old size", offsetof(hts_bundle_args, cookies), NULL, NULL,
           NULL, c, 1, HTS_TRUE);
  bc_write(dir, "no ncookies", offsetof(hts_bundle_args, ncookies), NULL, NULL,
           NULL, c, 1, HTS_TRUE);
  bc_write(dir, "old size paste", offsetof(hts_bundle_args, cookies), NULL,
           "a.test\tTRUE\t/\tFALSE\t0\tx\ty\n", NULL, c, 1, HTS_TRUE);
  // a paste's record outside the scope is not counted as dropped
  bc_write(dir, "paste other site", 0, NULL,
           "a.test\tTRUE\t/\tFALSE\t0\tx\ty\n"
           "c.test\tTRUE\t/\tFALSE\t0\tz\tw\n",
           NULL, NULL, 0, HTS_FALSE);
  // the own cookie leads the text, which must not then read as cURL
  c[4] = bc_cookie("s", "1", "x.b.test", HTS_TRUE);
  c[5] = bc_cookie("n", curl_payload, "curl", HTS_TRUE);
  bc_write(dir, "curl host", 0, "https://curl/", NULL, NULL, c + 4, 2,
           HTS_TRUE);
  c[6] = bc_cookie("a", "2", "192.0.2.1", HTS_TRUE);
  c[7] = bc_cookie("o", "3", "10.0.2.1", HTS_TRUE);
  bc_write(dir, "address", 0, "http://192.0.2.1/", NULL, NULL, c + 4, 4,
           HTS_TRUE);
  c[4] = bc_cookie("n1", "1", "..x.b.test", HTS_TRUE);
  c[5] = bc_cookie("n2", "2", "_x.b.test", HTS_TRUE);
  c[6] = bc_cookie("n3", "3", "X.B.TEST", HTS_TRUE);
  bc_write(dir, "odd labels", 0, NULL, NULL, NULL, c + 4, 3, HTS_TRUE);
  c[4] = bc_cookie("n", "1", "b\xc3\xa9.test", HTS_TRUE);
  c[5] = bc_cookie("d", "2", ".x.b\xc3\xa9.test", HTS_FALSE);
  // a cookie domain has no user or port, and a capital letter has no one form
  c[6] = bc_cookie("u", "3", "u\xc3\xbc@b\xc3\xa9.test", HTS_TRUE);
  c[7] = bc_cookie("p", "4", "b\xc3\xa9.test:8080", HTS_TRUE);
  c[8] = bc_cookie("e", "5", "B\xc3\x89.test", HTS_TRUE);
  bc_write(dir, "idn domain", 0, NULL, NULL, NULL, c + 4, 5, HTS_TRUE);
  // a host-only and a domain cookie of one name and path share a record
  c[4] = bc_cookie("sid", "A", "a.test", HTS_TRUE);
  c[5] = bc_cookie("sid", "B", ".A.test", HTS_FALSE);
  c[6] = bc_cookie("sid", "C", "a.test", HTS_TRUE);
  c[6].path = "/P";
  c[7] = bc_cookie("sid", "D", "a.test", HTS_TRUE);
  c[7].path = "/p";
  bc_write(dir, "same key", 0, NULL, NULL, NULL, c + 4, 4, HTS_TRUE);
  c[4] = bc_cookie("n", "1", "x.b.test", HTS_TRUE);
  c[4].expires = 1;
  bc_write(dir, "none usable", 0, NULL, NULL, NULL, c + 4, 1, HTS_TRUE);
  {
    const hts_browser_login_cookie *const one[] = {&c[4]};
    hts_bundle_args args;

    memset(&args, 0, sizeof(args));
    args.size = sizeof(args);
    args.folder = dir;
    args.url = "https://www.a.test/";
    args.cookies = one;
    args.ncookies = 1;
    args.flags = HTS_PASTE_KEEP_EMPTY;
    bc_run(&args, "none usable, keep empty", HTS_TRUE);
    args.url = NULL;
    args.flags = 0;
    c[4].expires = -1;
    bc_run(&args, "no url", HTS_TRUE);
  }

  // a cookie the bundle cannot keep is skipped and counted
  for (i = 0; i < sizeof(skips) / sizeof(skips[0]); i++) {
    const bc_case *const k = &skips[i];

    c[4] = bc_cookie("sid", "abc", ".a.test", HTS_FALSE);
    c[5] = bc_cookie(k->name, k->value, k->domain,
                     k->domain != NULL && k->domain[0] != '.');
    c[5].path = k->path;
    c[5].expires = k->expires;
    bc_write(dir, k->label, 0, NULL, NULL, NULL, c + 4, 2, HTS_FALSE);
  }
  big = malloct(COOKIE_MAX_PAIR + 2);
  assertf(big != NULL);
  memset(big, 'v', COOKIE_MAX_PAIR + 1);
  big[COOKIE_MAX_PAIR + 1] = '\0';
  c[4] = bc_cookie("sid", "abc", ".a.test", HTS_FALSE);
  c[5] = bc_cookie("n", big, "a.test", HTS_TRUE);
  bc_write(dir, "oversized", 0, NULL, NULL, NULL, c + 4, 2, HTS_FALSE);
  // the longest path cookies.txt loads back
  longpath[0] = '/';
  memset(longpath + 1, 'p', COOKIE_MAX_PATH - 1);
  longpath[COOKIE_MAX_PATH] = '\0';
  longpath[COOKIE_MAX_PATH - 1] = '\0';
  c[5] = bc_cookie("n", "1", "a.test", HTS_TRUE);
  c[5].path = longpath;
  bc_write(dir, "longest path", 0, NULL, NULL, NULL, c + 4, 2, HTS_FALSE);
  longpath[COOKIE_MAX_PATH - 1] = 'p';
  bc_write(dir, "too long path", 0, NULL, NULL, NULL, c + 4, 2, HTS_FALSE);
  // a domain cookie's field gets a leading dot
  memset(longdom, 'x', COOKIE_MAX_DOMAIN - 8);
  memcpy(longdom + COOKIE_MAX_DOMAIN - 8, ".a.test", 8);
  c[5] = bc_cookie("n", "1", longdom, HTS_TRUE);
  bc_write(dir, "longest host", 0, NULL, NULL, NULL, c + 4, 2, HTS_FALSE);
  c[5].host_only = HTS_FALSE;
  bc_write(dir, "too long domain", 0, NULL, NULL, NULL, c + 4, 2, HTS_FALSE);
  c[5].domain = longdom + 1;
  bc_write(dir, "longest domain", 0, NULL, NULL, NULL, c + 4, 2, HTS_FALSE);

  // the jar has no room for the start URL's site, which refuses the call
  big[4000] = '\0';
  for (i = 0; i < 10; i++) {
    snprintf(names[i], sizeof(names[i]), "n%d", (int) i);
    c[i] = bc_cookie(names[i], big, "a.test", HTS_TRUE);
  }
  bc_write(dir, "own overflow", 0, NULL, NULL, NULL, c, 10, HTS_TRUE);

  // the z record would end the text at the paste limit, and sid leads it
  for (i = 0; i < 65; i++) {
    snprintf(names[i], sizeof(names[i]), "n%d", (int) i);
    c[i] = bc_cookie(names[i], big, "b.test", HTS_TRUE);
  }
  c[65] = bc_cookie("z", "", "c.test", HTS_TRUE);
  c[66] = bc_cookie("sid", "abc", "a.test", HTS_TRUE);
  for (used = 0, i = 0; i < 67; i++)
    used += bc_record_len(&c[i]);
  assertf(used < BC_PASTE_MAX && BC_PASTE_MAX - used <= COOKIE_MAX_PAIR);
  last = strdupt(big);
  assertf(last != NULL);
  memset(last, 'w', BC_PASTE_MAX - used);
  last[BC_PASTE_MAX - used] = '\0';
  c[65].value = last;
  bc_write(dir, "at the paste limit", 0, NULL, NULL, NULL, c, 67, HTS_TRUE);
  freet(last);
  freet(big);

  // the scope list holds 256 sites, so 44 of these cookies are dropped
  many = calloct(1000, sizeof(*many));
  assertf(many != NULL);
  many[0] = bc_cookie("sid", "abc", "a.test", HTS_TRUE);
  for (i = 1; i < 300; i++) {
    snprintf(sites[i], sizeof(sites[i]), "d%d.test", (int) i);
    many[i] = bc_cookie("n", "1", sites[i], HTS_TRUE);
  }
  bc_write(dir, "scope full", 0, NULL, NULL, NULL, many, 300, HTS_FALSE);
  bc_write(dir, "scope just full", 0, NULL, NULL, NULL, many, 256, HTS_FALSE);
  // a full jar must load back in file order, whichever record comes last
  big = malloct(4001);
  assertf(big != NULL);
  memset(big, 'v', 4000);
  big[4000] = '\0';
  many[0] = bc_cookie("n0", "x", "www.own.test", HTS_TRUE);
  for (i = 1; i < 8; i++) {
    snprintf(sites[i], sizeof(sites[i]), "f.o%d.test", (int) i);
    many[i] = bc_cookie("n", big, sites[i], HTS_TRUE);
  }
  many[8] = bc_cookie("n", big + 3900, "x1.ox1.test", HTS_TRUE);
  many[9] = bc_cookie("n", big + 4000 - 1350, "x2.ox2.test", HTS_TRUE);
  many[9].path = "/pp";
  many[9].expires = 2000000000;
  many[9].secure = HTS_TRUE;
  many[9].http_only = HTS_TRUE;
  bc_write(dir, "jar order", 0, "https://www.own.test/", NULL, NULL, many, 10,
           HTS_FALSE);
  // the start URL's site alone fills the jar past the slack the hosts leave
  for (i = 0; i < 8; i++) {
    snprintf(keys[i], sizeof(keys[i]), "n%d", (int) i);
    many[i] = bc_cookie(keys[i], big, "www.own.test", HTS_TRUE);
  }
  many[7].value = big + 4000 - 1480;
  many[8] = bc_cookie("n", "1", "o.test", HTS_TRUE);
  bc_write(dir, "own past the slack", 0, "https://www.own.test/", NULL, NULL,
           many, 9, HTS_FALSE);
  // a domain cookie's text keeps its dot, so it loads back the same size
  many[0] = bc_cookie("sid", "1", "www.own.test", HTS_TRUE);
  for (i = 1; i < 996; i++) {
    snprintf(keys[i], sizeof(keys[i]), "n%d", (int) i);
    many[i] = bc_cookie(keys[i], "v", ".o.test", HTS_FALSE);
  }
  bc_write(dir, "many domain cookies", 0, "https://www.own.test/", NULL, NULL,
           many, 996, HTS_FALSE);
  freet(big);
  freet(many);

  // caller misuse refuses the call
  c[0] = bc_cookie("sid", "abc", ".a.test", HTS_FALSE);
  c[1] = bc_cookie("t", "3", "a.test", HTS_TRUE);
  c[1].size = (uint32_t) HTS_BL_COOKIE_SIZE_1 - 1;
  bc_write(dir, "small", 0, NULL, NULL, NULL, c, 2, HTS_TRUE);
  c[1].size = 0;
  bc_write(dir, "null entry", 0, NULL, NULL, NULL, c, 2, HTS_TRUE);
  bc_write(dir, "null array", 0, NULL, NULL, NULL, NULL, 1, HTS_TRUE);
  return 0;
}

const struct selftest_entry selftests_bundle[] = {
    {"bundlecut", "<url>", "the login bundle a start URL names", st_bundlecut},
    {"bundle",
     "<dir> <url>... [host:<adr>]... [login:<adr>]... [start:<adr>]... "
     "[hide:<text>]... [jar:<file>] [twice] [b0]",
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
     "<dir> <file> [agent:<ua>] [url:<url>] [hosts:<list>] [login:<url>] "
     "[name:<name>] [oldsize] [loginsize] [dry] [keep] [merge] "
     "[header:<line>]... [headerfile:<file>]...",
     "turn a pasted cURL command or cookies.txt into a login bundle", st_paste},
    {"bundlecookies", "<dir>",
     "hts_bundle_write() with cookies from a browser login window",
     st_bundlecookies},
    {"pasterace", "<dir> <rounds>",
     "two threads write the same login bundle at once", st_pasterace},
    {"livelogin", "<dir>",
     "hts_add_cookie() and hts_reload_bundles() reach the jar in order",
     st_livelogin},
    {NULL, NULL, NULL, NULL},
};
