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
/* File: htsname_selftest.c subroutines:                        */
/*       self-tests for URL parsing and save-name building      */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"

#include <limits.h>

static int st_refname(httrackp *opt, int argc, char **argv) {
  char name[64];

  if (!url_savename_refname(argv[0], argv[1], HTS_BUF(name)))
    return 1;
  printf("refname=%s\n", name);
  return 0;
}

static int st_simplify(httrackp *opt, int argc, char **argv) {
  char path[HTS_URLMAXSIZE * 2];

  if (!strclipbuff(path, sizeof(path), argv[0]))
    return 1;
  fil_simplifie(path);
  printf("simplified=%s\n", path);
  return 0;
}

static int st_expandhome(httrackp *opt, int argc, char **argv) {
  String path = STRING_EMPTY;

  StringCopy(path, argv[0]);
  expand_home(&path);
  printf("expanded=%s\n", StringBuff(path));
  StringFree(path);
  return 0;
}

static int st_relative(httrackp *opt, int argc, char **argv) {
  char s[HTS_URLMAXSIZE * 2];

  // a third argument "ci" ignores case, as the travel rules do
  if ((argc > 2 && strcmp(argv[2], "ci") == 0 ? lienrelatif_ci : lienrelatif)(
          HTS_BUF(s), argv[0], argv[1]) == 0)
    printf("relative=%s\n", s);
  else
    printf("relative=<ERROR>\n");
  return 0;
}

static int st_resolve(httrackp *opt, int argc, char **argv) {
  lien_adrfil af;
  int r;

  // a fourth argument "start" resolves as a link on the start page
  r = (argc > 3 && strcmp(argv[3], "start") == 0
           ? ident_url_relatif_start
           : ident_url_relatif)(argv[0], argv[1], argv[2], &af);
  if (r == 0)
    printf("adr=%s fil=%s\n", af.adr, af.fil);
  else
    printf("error=%d\n", r);
  return 0;
}

/* Print the ":port" jump_toport_const() finds in a URL, or "(none)". */
static int st_toport(httrackp *opt, int argc, char **argv) {
  int i;

  for (i = 0; i < argc; i++) {
    const char *const port = jump_toport_const(argv[i]);

    printf("%s\n", port != NULL ? port : "(none)");
  }
  return 0;
}

/* Split a URL into (adr, fil), or print "error" if rejected. A second arg pads
   the URL with that many 'a's to reach lengths a CLI arg can't. */
/* Every ident_url_relatif() arm has to keep fil under HTS_URLMAXSIZE, because
   callers rebuild "http://" + adr + "/" + fil into a buffer sized from that. */
static int st_identrel(httrackp *opt, int argc, char **argv) {
  static const char *const heads[] = {"?", "r", "/", ""};
  const size_t nheads = sizeof(heads) / sizeof(heads[0]);
  char BIGSTK origin[HTS_URLMAXSIZE * 2];
  char BIGSTK lien[HTS_URLMAXSIZE * 2];
  lien_adrfil af;
  size_t k, pad;

  /* origin_fil just under the ceiling its own entry test allows */
  origin[0] = '/';
  memset(origin + 1, 'o', HTS_URLMAXSIZE - 3);
  origin[HTS_URLMAXSIZE - 2] = '\0';
  for (k = 0; k < nheads; k++) {
    const size_t head = strlen(heads[k]);

    for (pad = 0; head + pad + 2 < HTS_URLMAXSIZE; pad += 97) {
      memcpy(lien, heads[k], head);
      memset(lien + head, 'q', pad);
      lien[head + pad] = '\0';
      if (ident_url_relatif(lien, "www.example.com", origin, &af) >= 0) {
        assertf(strlen(af.adr) < HTS_URLMAXSIZE);
        assertf(strlen(af.fil) < HTS_URLMAXSIZE);
      }
    }
  }
  printf("identrel self-test OK\n");
  return 0;
}

static int st_identurl(httrackp *opt, int argc, char **argv) {
  lien_adrfil af;
  char *url;
  size_t len, pad = 0;

  if (argc >= 2)
    pad = (size_t) atoi(argv[1]);
  len = strlen(argv[0]);
  url = malloct(len + pad + 1);
  memcpy(url, argv[0], len);
  memset(url + len, 'a', pad);
  url[len + pad] = '\0';
  if (ident_url_absolute(url, &af) >= 0)
    printf("adr=%s fil=%s\n", af.adr, af.fil);
  else
    printf("error\n");
  freet(url);
  return 0;
}

/* A 2047-byte hostless "?"-URL must not abort once '/' makes fil 2048. */
static int st_identabs(httrackp *opt, int argc, char **argv) {
  lien_adrfil af;
  const size_t len =
      sizeof(af.fil) - 1; /* 2047: max URL the top guard admits */
  char *url = malloct(len + 1);

  url[0] = '?';
  memset(url + 1, 'a', len - 1);
  url[len] = '\0';
  assertf(ident_url_absolute(url, &af) == -1);
  freet(url);
  /* valid URLs still parse, so the guard is not over-rejecting */
  assertf(ident_url_absolute("http://www.example.com/a/b/c.html?x=1", &af) ==
          0);
  assertf(ident_url_absolute("www.foo.com?bar=1", &af) == 0);
  printf("identabs self-test OK\n");
  return 0;
}

/* Is s non-NULL and equal to want? */
static hts_boolean st_is(const char *s, const char *want) {
  return s != NULL && strcmp(s, want) == 0;
}

/* Only a scheme's own default port is stripped (#638, #614, #627). */
static int st_stripport(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *in, *out;
  } cases[] = {
      {"http://127.0.0.1:80/x", "http://127.0.0.1/x"},
      {"http://127.0.0.1:080/x", "http://127.0.0.1/x"},
      {"http://127.0.0.1:0080/x", "http://127.0.0.1/x"},
      {"http://127.0.0.1:80", "http://127.0.0.1"},
      {"http://127.0.0.1:0081/x", "http://127.0.0.1:0081/x"},
      {"http://127.0.0.1:81/x", "http://127.0.0.1:81/x"},
      {"http://127.0.0.1:8080/x", "http://127.0.0.1:8080/x"},
      {"http://127.0.0.1:4294967376/x", "http://127.0.0.1:4294967376/x"},
      {"http://127.0.0.1/x", "http://127.0.0.1/x"},
      {"https://127.0.0.1:443/x", "https://127.0.0.1/x"},
      {"https://127.0.0.1:80/x", "https://127.0.0.1:80/x"},
      // Scheme match is case-insensitive: HTTPS' default is 443, so :80 stays.
      {"HTTPS://127.0.0.1:80/x", "HTTPS://127.0.0.1:80/x"},
      {"ftp://127.0.0.1:21/x", "ftp://127.0.0.1/x"},
      {"ftp://127.0.0.1:80/x", "ftp://127.0.0.1:80/x"},
      {"http://127.0.0.1:443/x", "http://127.0.0.1:443/x"},
      // A ":80" past the authority is part of the path, query or fragment.
      {"http://127.0.0.1/x:80", "http://127.0.0.1/x:80"},
      {"http://127.0.0.1/a:80b", "http://127.0.0.1/a:80b"},
      {"http://127.0.0.1/q?u=1:80", "http://127.0.0.1/q?u=1:80"},
      {"http://127.0.0.1?u=1:80", "http://127.0.0.1?u=1:80"},
      {"http://127.0.0.1?u=a@b:80", "http://127.0.0.1?u=a@b:80"},
      {"http://127.0.0.1#f:80", "http://127.0.0.1#f:80"},
      {"http://[::1]/x:80", "http://[::1]/x:80"},
      {"https://127.0.0.1/x:443", "https://127.0.0.1/x:443"},
      {"http://127.0.0.1:80/x:80", "http://127.0.0.1/x:80"},
      {"http://127.0.0.1:80?x]", "http://127.0.0.1?x]"},
      {"http://[::1]:80/x", "http://[::1]/x"},
      // a port that is not all digits is no default port to strip
      {"http://h.test:80.evil.test/x", "http://h.test:80.evil.test/x"},
      {"http://h.test:80evil.test/x", "http://h.test:80evil.test/x"},
      {"http://h.test:80.evil.test", "http://h.test:80.evil.test"},
      {"http://h.test:80.evil.test?q", "http://h.test:80.evil.test?q"},
      {"https://h.test:443.evil.test/x", "https://h.test:443.evil.test/x"},
  };

  static const struct {
    const char *in, *origin, *out;
  } slashes[] = {
      {"//localhost:80/z", "https://a.example", "//localhost:80/z"},
      {"//b.example:443/p", "https://a.example", "//b.example/p"},
      {"//b.example:443/p", "HTTPS://a.example", "//b.example/p"},
      {"//localhost:80/z", "a.example", "//localhost/z"},
      {"//localhost:80/z", NULL, "//localhost/z"},
      {"//b.example:443/p", "a.example", "//b.example:443/p"},
      {"//b.example:21/p", "ftp://a.example", "//b.example:21/p"},
      {"//b.example:80/p", "ftp://a.example", "//b.example/p"},
      {"//b.example:80.evil.test/p", NULL, "//b.example:80.evil.test/p"},
  };

  size_t k;

  for (k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
    char BIGSTK buff[HTS_URLMAXSIZE * 2];

    strcpybuff(buff, cases[k].in);
    hts_strip_default_port(HTS_BUF(buff), NULL);
    assertf(strcmp(buff, cases[k].out) == 0);
  }
  // a "//" link takes the scheme it resolves to
  for (k = 0; k < sizeof(slashes) / sizeof(slashes[0]); k++) {
    char BIGSTK buff[HTS_URLMAXSIZE * 2];

    strcpybuff(buff, slashes[k].in);
    hts_strip_default_port(HTS_BUF(buff), slashes[k].origin);
    assertf(strcmp(buff, slashes[k].out) == 0);
  }
  printf("stripport self-test OK\n");
  return 0;
}

/* A poisoned run right behind a destination catches whatever a bounded write
   appends past its end; save[] ends lien_adrfilsave (#1269). */
#define ST_POISON 0x5a
#define ST_SAVENAME_CANARY 128

/* an off-by-one terminator writes a NUL, which a zero poison could not see */
enum { st_poison_is_not_nul = 1 / (ST_POISON != 0) };

/* Does the run from `from` to `size` still hold the poison? */
static hts_boolean st_poison_intact(const char *label, const char *buf,
                                    size_t from, size_t size) {
  size_t i;

  for (i = size; i > from; i--) {
    if (buf[i - 1] != (char) ST_POISON) {
      fprintf(stderr, "%s: wrote %d byte(s) past the end\n", label,
              (int) (i - from));
      return HTS_FALSE;
    }
  }
  return HTS_TRUE;
}

/* Return the tail of PATH from the '.' that hts_path_ext_dot() finds, or
   "(none)". */
static const char *st_ext_dot(const char *path, const char *seps) {
  const char *const dot = hts_path_ext_dot(path, seps);

  return dot != NULL ? dot : "(none)";
}

/* hts_fil_ext() stops at '?' and counts a dot in a directory, while
   hts_path_ext_dot() stays in the last segment and ignores '?'. */
static int st_getext(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *fil;
    const char *ext;   /* hts_fil_ext */
    const char *slash; /* hts_path_ext_dot(fil, "/") */
    const char *both;  /* hts_path_ext_dot(fil, "/\\") */
  } cases[] = {
      {"x.php", "php", ".php", ".php"},
      {"x.php?id=3", "php", ".php?id=3", ".php?id=3"},
      {"x.php?id=3.txt", "php", ".txt", ".txt"},
      {"x.PHP?a", "PHP", ".PHP?a", ".PHP?a"},
      {"x.php?", "php", ".php?", ".php?"},
      {"?x.php", "", ".php", ".php"},
      {"foo", "", "(none)", "(none)"},
      {"", "", "(none)", "(none)"},
      {"x.", "", ".", "."},
      {"a..", "", ".", "."},
      {".htaccess", "htaccess", ".htaccess", ".htaccess"},
      {"/v1.2/page", "2/page", "(none)", "(none)"},
      {"/v1.2/", "2/", "(none)", "(none)"},
      {"/a.b\\c", "b\\c", ".b\\c", "(none)"},
      {"/a\\b.c", "c", ".c", ".c"},
      {"a.html#f.g", "g", ".g", ".g"},
      {"/a.b/c.d/e.f", "f", ".f", ".f"},
  };

  size_t k;
  int rc = 0;

  for (k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
    const hts_span ext = hts_fil_ext(cases[k].fil);
    const char *const slash = st_ext_dot(cases[k].fil, "/");
    const char *const both = st_ext_dot(cases[k].fil, "/\\");

    if (!hts_span_eq(ext, hts_span_of(cases[k].ext)) ||
        strcmp(slash, cases[k].slash) != 0 ||
        strcmp(both, cases[k].both) != 0) {
      fprintf(stderr, "getext: [%s] gave [%.*s] [%s] [%s]\n", cases[k].fil,
              (int) ext.len, ext.p, slash, both);
      rc = 1;
    }
  }

  /* a parameterised URL types as the bare one, in any case */
  if (!is_dyntype(hts_fil_ext("x.php?id=3")) ||
      !is_dyntype(hts_fil_ext("x.PHP")) || is_dyntype(hts_fil_ext("x.php5")) ||
      is_dyntype(hts_fil_ext("x")) || !is_dyntype(hts_fil_ext("x.cgi"))) {
    fprintf(stderr, "getext: is_dyntype is wrong\n");
    rc = 1;
  }
  if (ishtml_ext(hts_span_of("HTM")) != 1 ||
      ishtml_ext(hts_span_of("htmx")) != 1 ||
      ishtml_ext(hts_span_of("html")) != 1 ||
      ishtml_ext(hts_span_of("xhtml")) != -1 ||
      ishtml_ext(hts_span_of("")) != -1) {
    fprintf(stderr, "getext: ishtml_ext is wrong\n");
    rc = 1;
  }

  printf("getext self-test %s\n", rc == 0 ? "OK" : "FAILED");
  return rc;
}

/* Write the bytes a body= style argument decodes to into path. */
static hts_boolean st_savename_write_body(const char *path, const char *arg) {
  char BIGSTK data[1024];
  const size_t n = st_decode_body(arg, HTS_BUF(data));
  FILE *const fp = fopen(path, "wb");

  if (fp == NULL || !hts_fwrite_exact(data, n, fp)) {
    fprintf(stderr, "savename: can not write %s\n", path);
    if (fp != NULL)
      fclose(fp);
    return HTS_FALSE;
  }
  fclose(fp);
  return HTS_TRUE;
}

/* Copies src into dst with its '*' expanded to pad bytes of padunit. Is there a
   '*' and room for the result? */
static hts_boolean st_expand_pad(hts_buf dst, const char *src, int pad,
                                 const char *padunit) {
  const char *const star = strchr(src, '*');
  const size_t unit = strlen(padunit);
  size_t head, j;

  if (star == NULL || pad < 0 || strlen(src) > dst.size ||
      (size_t) pad > dst.size - strlen(src))
    return HTS_FALSE;
  head = (size_t) (star - src);
  memcpy(dst.p, src, head);
  for (j = 0; j < (size_t) pad; j++)
    dst.p[head + j] = padunit[j % unit];
  strlcpybuff(dst.p + head + pad, star + 1, dst.size - head - pad);
  return HTS_TRUE;
}

static int st_savename(httrackp *opt, int argc, char **argv) {
  struct {
    lien_adrfilsave afs;
    char canary[ST_SAVENAME_CANARY];
  } probe;

  /* the canary is only behind save[] if the struct has no trailing padding */
  enum {
    st_savename_packed =
        1 / (offsetof(lien_adrfilsave, save) + sizeof(probe.afs.save) ==
             sizeof(lien_adrfilsave))
  };

  lien_adrfilsave *const afs = &probe.afs;
  cache_back cache;
  struct_back *sback;
  hash_struct hash;
  lien_back headers;
  const char *adr = "www.example.com";
  const char *cdispo = NULL;
  const char *body = NULL;
  const char *cached = NULL;
  /* the key and status of the cached= entry, and the cache mode reading it */
  const char *cachedadr = NULL, *cachedfil = NULL;
  int cachedcode = HTTP_OK, cachemode = HTS_CACHE_PRIORITY;
  /* slot=<fil>|<body>: a transfer of this host's <fil> in flight */
  const char *slot = NULL;
  int slot_at = -1;
  const char *tmpbody = NULL;
  const char *coding = NULL;
  const char *bodyfile = "st-savename-body.tmp";
  const char *tmpbodyfile = "st-savename-tmpfile.tmp";
  int statuscode = HTTP_OK, status = 0;
  int filpad = 0, adrpad = 0, tplpad = 0, htmlpad = 0;
  const char *first = NULL;
  const char *padunit = "a"; /* the bytes filpad repeats */
  int nosback = 0;
  int rc = 0;
  int i;

  /* knobs first: hash_init and the prior links depend on them */
  for (i = 2; i < argc; i++) {
    const char *const a = argv[i];

    if (strncmp(a, "adr=", 4) == 0)
      adr = a + 4;
    else if (strncmp(a, "cdispo=", 7) == 0)
      cdispo = a + 7;
    else if (strncmp(a, "statuscode=", 11) == 0)
      statuscode = atoi(a + 11);
    else if (strncmp(a, "status=", 7) == 0)
      status = atoi(a + 7);
    else if (strncmp(a, "strip=", 6) == 0)
      StringCopy(opt->strip_query, a + 6);
    else if (strncmp(a, "urlhack=", 8) == 0)
      opt->urlhack = atoi(a + 8) ? HTS_TRUE : HTS_FALSE;
    else if (strncmp(a, "no-www=", 7) == 0)
      opt->no_www_dedup = atoi(a + 7) ? HTS_TRUE : HTS_FALSE;
    else if (strncmp(a, "no-slash=", 9) == 0)
      opt->no_slash_dedup = atoi(a + 9) ? HTS_TRUE : HTS_FALSE;
    else if (strncmp(a, "no-query=", 9) == 0)
      opt->no_query_dedup = atoi(a + 9) ? HTS_TRUE : HTS_FALSE;
    else if (strncmp(a, "n83=", 4) == 0)
      opt->savename_83 = atoi(a + 4);
    else if (strncmp(a, "type=", 5) == 0)
      opt->savename_type = atoi(a + 5);
    else if (strncmp(a, "proxy=", 6) == 0) { /* -P */
      StringCopy(opt->proxy.name, a + 6);
      opt->proxy.active = 1;
    } else if (strncmp(a, "ftpproxy=", 9) == 0) /* -%f */
      opt->ftp_proxy = atoi(a + 9) ? HTS_TRUE : HTS_FALSE;
    else if (strncmp(a, "clean=", 6) == 0) /* --clean-urls */
      opt->clean_urls = atoi(a + 6) ? HTS_TRUE : HTS_FALSE;
    else if (strncmp(a, "body=", 5) == 0)
      body = a + 5;
    else if (strncmp(a, "tmpbody=", 8) == 0) /* the slot's tmpfile */
      tmpbody = a + 8;
    else if (strncmp(a, "coding=", 7) == 0) /* Content-Encoding */
      coding = a + 7;
    else if (strncmp(a, "cached=", 7) == 0)
      cached = a + 7;
    else if (strncmp(a, "cachedadr=", 10) == 0)
      cachedadr = a + 10;
    else if (strncmp(a, "cachedfil=", 10) == 0)
      cachedfil = a + 10;
    else if (strncmp(a, "cachedcode=", 11) == 0)
      cachedcode = atoi(a + 11);
    else if (strncmp(a, "cachemode=", 10) == 0)
      cachemode = atoi(a + 10);
    else if (strncmp(a, "slot=", 5) == 0)
      slot = a + 5;
    else if (strncmp(a, "filpad=", 7) == 0)
      filpad = atoi(a + 7);
    else if (strncmp(a, "adrpad=", 7) == 0) /* as filpad, for adr= */
      adrpad = atoi(a + 7);
    else if (strncmp(a, "tplpad=", 7) == 0) /* as filpad, for userdef= */
      tplpad = atoi(a + 7);
    else if (strncmp(a, "padunit=", 8) == 0 && a[8] != '\0')
      padunit = a + 8;
    else if (strncmp(a, "u=", 2) == 0) /* -u */
      opt->check_type = atoi(a + 2);
    else if (strncmp(a, "delayed=", 8) == 0) /* -%N */
      opt->savename_delayed = (hts_savename_delayed) atoi(a + 8);
    else if (strncmp(a, "htmlpad=", 8) == 0) /* an -O path longer than argv */
      htmlpad = atoi(a + 8);
    else if (strncmp(a, "first=", 6) == 0) /* a fil named and recorded first */
      first = a + 6;
    else if (strncmp(a, "nosback=", 8) == 0) /* as -#C: no backing at all */
      nosback = atoi(a + 8);
    else if (strncmp(a, "userdef=", 8) == 0) { /* -N, which selects type -1 */
      StringCopy(opt->savename_userdef, a + 8);
      opt->savename_type = -1;
    } else if (strncmp(a, "prior=", 6) != 0 && strncmp(a, "miss=", 5) != 0) {
      fprintf(stderr, "savename: unknown arg '%s'\n", a);
      return 1;
    }
  }
  /* -N is the only thing that selects type -1, and it always sets the template
     the naming path then walks; without one url_savename reads a NULL. */
  if (opt->savename_type == -1 && StringLength(opt->savename_userdef) == 0) {
    fprintf(stderr, "savename: type=-1 needs a userdef= template\n");
    return 1;
  }
  if (tplpad > 0) {
    char BIGSTK tpl[HTS_URLMAXSIZE * 4];

    if (!st_expand_pad(HTS_BUF(tpl), StringBuff(opt->savename_userdef), tplpad,
                       padunit)) {
      fprintf(stderr, "savename: tplpad needs a '*' in userdef, and room\n");
      return 1;
    }
    StringCopy(opt->savename_userdef, tpl);
  }
  if (htmlpad > 0) {
    char BIGSTK html[HTS_URLMAXSIZE * 2];

    if ((size_t) htmlpad >= sizeof(html)) {
      fprintf(stderr, "savename: htmlpad too large\n");
      return 1;
    }
    memset(html, 'p', (size_t) htmlpad);
    html[htmlpad] = '\0';
    StringCopy(opt->path_html_utf8, html);
  }
  memset(&probe, 0, sizeof(probe));
  memset(probe.canary, ST_POISON, sizeof(probe.canary));
  if (adrpad > 0) {
    if (!st_expand_pad(HTS_BUF(afs->af.adr), adr, adrpad, padunit)) {
      fprintf(stderr, "savename: adrpad needs a '*' in the adr, and room\n");
      return 1;
    }
  } else {
    strcpybuff(afs->af.adr, adr);
  }
  if (filpad > 0) {
    /* '*' stands for filpad bytes: a link longer than argv can carry, argv
       being capped at HTS_CDLMAXSIZE (htscoremain.c) */
    if (!st_expand_pad(HTS_BUF(afs->af.fil), argv[0], filpad, padunit)) {
      fprintf(stderr, "savename: filpad needs a '*' in the fil, and room\n");
      return 1;
    }
  } else {
    strcpybuff(afs->af.fil, argv[0]);
  }

  memset(&cache, 0, sizeof(cache));
  if (cached != NULL) { /* cached=<content-type>|<save name> */
    char *dup = strdupt(cached);
    char *const sep = strchr(dup, '|');
    char locbuf[64] = "";
    htsblk cr;

    if (sep == NULL) {
      fprintf(stderr, "savename: cached needs ctype|save\n");
      freet(dup);
      return 1;
    }
    *sep = '\0';
    /* one-entry cache in cwd, reopened read-only; body is PNG magic on
       purpose: only the recorded name (X-Save) may drive the naming */
    StringCopy(opt->path_log, "");
    cache.type = 1;
    cache.log = cache.errlog = stderr;
    cache.hashtable = coucal_new(0);
    cache_init(&cache, opt);
    hts_init_htsblk(&cr);
    cr.statuscode = cachedcode;
    strcpybuff(cr.msg, "OK");
    strcpybuff(cr.contenttype, dup);
    cr.location = locbuf;
    cr.adr = strdupt("\x89PNG\r\n\x1a\n");
    cr.size = 8;
    cache_add(opt, &cache, &cr, cachedadr != NULL ? cachedadr : adr,
              cachedfil != NULL ? cachedfil : argv[0], sep + 1, 1, NULL);
    freet(cr.adr);
    st_cache_close(opt, &cache); /* the memset below orphans what it holds */
    memset(&cache, 0, sizeof(cache));
    cache.type = (hts_cachemode) cachemode;
    cache.log = cache.errlog = stderr;
    cache.hashtable = coucal_new(0);
    cache.ro = 1;
    cache_init(&cache, opt);
    freet(dup);
  } else {
    cache.hashtable = (void *) coucal_new(0);
  }

  st_mirror_wiring(opt, &sback, &hash, nosback ? HTS_FALSE : HTS_TRUE);
  if (slot != NULL && sback != NULL) {
    const char *const bar = strchr(slot, '|');
    lien_back *b;

    slot_at = back_search_quick(sback);
    if (bar == NULL || slot_at < 0) {
      fprintf(stderr, "savename: slot needs fil|body, and a free slot\n");
      rc = 1;
      goto cleanup;
    }
    b = &sback->lnk[slot_at];
    strcpybuff(b->url_adr, afs->af.adr);
    strclipbuff(b->url_fil,
                hts_min_size((size_t) (bar - slot) + 1, sizeof(b->url_fil)),
                slot);
    b->r.adr = strdupt(bar + 1);
    b->r.size = (LLint) strlen(bar + 1);
    b->status = STATUS_TRANSFER;
  }

  for (i = 2; i < argc; i++) {
    if (strncmp(argv[i], "prior=", 6) == 0) {
      char *dup = strdupt(argv[i] + 6);
      char *const p1 = strchr(dup, '|');
      char *const p2 = p1 != NULL ? strchr(p1 + 1, '|') : NULL;
      /* optional former (pre-redirect) adr|fil */
      char *const p3 = p2 != NULL ? strchr(p2 + 1, '|') : NULL;
      char *const p4 = p3 != NULL ? strchr(p3 + 1, '|') : NULL;

      if (p2 == NULL || (p3 != NULL && p4 == NULL)) {
        fprintf(stderr, "savename: prior needs adr|fil|sav[|adr|fil]\n");
        freet(dup);
        rc = 1;
        goto cleanup;
      }
      *p1 = *p2 = '\0';
      if (p3 != NULL)
        *p3 = *p4 = '\0';
      if (!hts_record_link(opt, dup, p1 + 1, p2 + 1, p3 != NULL ? p3 + 1 : "",
                           p3 != NULL ? p4 + 1 : "", NULL)) {
        freet(dup);
        rc = 1;
        goto cleanup;
      }
      freet(dup);
    } else if (strncmp(argv[i], "miss=", 5) == 0) { /* a failed script guess */
      hts_guess_miss BIGSTK miss;
      char *dup = strdupt(argv[i] + 5);
      char *const p1 = strchr(dup, '|');
      char *const p2 = p1 != NULL ? strchr(p1 + 1, '|') : NULL;

      if (p2 == NULL) {
        fprintf(stderr, "savename: miss needs adr|fil|sav\n");
        freet(dup);
        rc = 1;
        goto cleanup;
      }
      *p1 = *p2 = '\0';
      memset(&miss, 0, sizeof(miss));
      strcpybuff(miss.guess.adr, dup);
      strcpybuff(miss.guess.fil, p1 + 1);
      miss.afs.af = miss.guess;
      strcpybuff(miss.afs.save, p2 + 1);
      hash_guess_miss_add(&hash, &miss);
      freet(dup);
    }
  }

  memset(&headers, 0, sizeof(headers));
  headers.status = status;
  headers.r.statuscode = statuscode;
  strcpybuff(headers.r.contenttype, argv[1]);
  if (cdispo != NULL)
    strcpybuff(headers.r.cdispo, cdispo);
  strcpybuff(headers.url_fil, afs->af.fil);
  if (coding != NULL) {
    strcpybuff(headers.r.contentencoding, coding);
    headers.r.compressed = 1;
  }
  if (body != NULL) { /* leading body bytes, read via url_sav */
    if (!st_savename_write_body(bodyfile, body)) {
      rc = 1;
      goto cleanup;
    }
    strcpybuff(headers.url_sav, bodyfile);
    /* the sniff reads only files the slot wrote */
    headers.r.is_write = HTS_TRUE;
  }
  if (tmpbody != NULL) {
    if (!st_savename_write_body(tmpbodyfile, tmpbody)) {
      rc = 1;
      goto cleanup;
    }
    strcpybuff(headers.tmpfile_buffer, tmpbodyfile);
    headers.tmpfile = headers.tmpfile_buffer;
  }

  if (first != NULL) {
    lien_adrfilsave BIGSTK fa;

    memset(&fa, 0, sizeof(fa));
    strcpybuff(fa.af.adr, afs->af.adr);
    strcpybuff(fa.af.fil, first);
    assertf(url_savename(&fa, NULL, NULL, NULL, opt, sback, &cache, &hash, 0, 0,
                         &headers) == 0);
    if (!hts_record_link(opt, fa.af.adr, fa.af.fil, fa.save, "", "", NULL)) {
      rc = 1;
      goto cleanup;
    }
  }
  assertf(url_savename(afs, NULL, NULL, NULL, opt, sback, &cache, &hash, 0, 0,
                       &headers) == 0);
  if (body != NULL)
    (void) UNLINK(bodyfile);
  if (tmpbody != NULL)
    (void) UNLINK(tmpbodyfile);
  if (!st_poison_intact("savename: save[]", probe.canary, 0,
                        sizeof(probe.canary)))
    rc = 1;
  else
    printf("savename: %s\n", afs->save);

cleanup:
  if (slot_at >= 0) {
    freet(sback->lnk[slot_at].r.adr);
    sback->lnk[slot_at].r.size = 0;
    sback->lnk[slot_at].status = STATUS_FREE;
  }
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  return rc;
}

/* Case variants of one name each take the next free suffix, and the walk to it
   must not probe every suffix already taken: a page can list thousands. */
static int st_savename_collide(httrackp *opt, int argc, char **argv) {
  /* each letter's case varies, giving 2^11 paths */
  static const char word[] = "abcdefghijk";
  const int count = 2048;
  cache_back cache;
  struct_back *sback = NULL;
  hash_struct hash;
  int pass, k, rc = 0;

  StringCopy(opt->path_html_utf8, "");
  opt->savename_delayed = HTS_SAVENAME_DELAYED_NONE;
  memset(&cache, 0, sizeof(cache));
  cache.hashtable = coucal_new(0);
  cache.cached_tests = coucal_new(0);
  coucal_value_is_malloc(cache.cached_tests, 1);
  st_mirror_wiring(opt, &sback, &hash, HTS_FALSE);

  /* the second pass names the same links with the host's case changed */
  for (pass = 0; pass < 2 && rc == 0; pass++) {
    for (k = 0; k < count && rc == 0; k++) {
      lien_adrfilsave afs;
      char want[64];
      size_t j;

      memset(&afs, 0, sizeof(afs));
      strcpybuff(afs.af.adr, pass == 0 ? "example.com" : "EXAMPLE.com");
      strcpybuff(afs.af.fil, "/");
      strcatbuff(afs.af.fil, word);
      for (j = 0; j < sizeof(word) - 1; j++) {
        if ((k >> j) & 1)
          afs.af.fil[1 + j] =
              (char) hts_toupper((unsigned char) afs.af.fil[1 + j]);
      }
      strcatbuff(afs.af.fil, ".html");
      assertf(url_savename(&afs, NULL, NULL, NULL, opt, sback, &cache, &hash, 0,
                           0, NULL) == 0);
      snprintf(want, sizeof(want), "example.com%.*s", (int) sizeof(word),
               afs.af.fil);
      if (k != 0)
        snprintf(want + strlen(want), sizeof(want) - strlen(want), "-%d",
                 k + 1);
      strcatbuff(want, ".html");
      if (strcmp(afs.save, want) != 0) {
        fprintf(stderr, "savename-collide: %s%s named %s, not %s\n", afs.af.adr,
                afs.af.fil, afs.save, want);
        rc = 1;
      } else if (pass == 0 && !hts_record_link(opt, afs.af.adr, afs.af.fil,
                                               afs.save, "", "", NULL)) {
        rc = 1;
      }
    }
  }
  /* each name costs a few probes; probing every taken suffix costs count^2/2 */
  if (rc == 0 && hash.savename_probes > (size_t) count * 3) {
    fprintf(stderr, "savename-collide: %d names took %lu probes\n", count,
            (unsigned long) hash.savename_probes);
    rc = 1;
  }
  if (rc == 0)
    printf("savename-collide: %d names, %lu probes\n", count,
           (unsigned long) hash.savename_probes);
  /* Suffix INT_MAX takes no increment, so the names after it restart at -2.
     Pass one takes WRAP+1 names below it, INT_MAX, and one after it. Pass two
     starts one higher, so each of its walks crosses both runs and the step
     between. */
  if (rc == 0) {
    const int wrap = 1000;
    const size_t probes = hash.savename_probes;
    int taken = 0;

    for (pass = 0; pass < 2 && rc == 0; pass++) {
      const int links = pass == 0 ? wrap + 3 : wrap;

      for (k = 0; k < links && rc == 0; k++, taken++) {
        lien_adrfilsave afs;
        char want[64];
        size_t j;

        memset(&afs, 0, sizeof(afs));
        strcpybuff(afs.af.adr, "example.com");
        snprintf(afs.af.fil, sizeof(afs.af.fil), "/%s-%d.html", word,
                 INT_MAX - 1 - wrap + pass);
        for (j = 0; j < sizeof(word) - 1; j++) {
          if ((k >> j) & 1)
            afs.af.fil[1 + j] =
                (char) hts_toupper((unsigned char) afs.af.fil[1 + j]);
        }
        assertf(url_savename(&afs, NULL, NULL, NULL, opt, sback, &cache, &hash,
                             0, 0, NULL) == 0);
        if (taken <= wrap + 1)
          snprintf(want, sizeof(want), "example.com%.*s-%d.html",
                   (int) sizeof(word), afs.af.fil, INT_MAX - 1 - wrap + taken);
        else
          snprintf(want, sizeof(want), "example.com%.*s-%d-%d.html",
                   (int) sizeof(word), afs.af.fil, INT_MAX, taken - wrap);
        if (strcmp(afs.save, want) != 0) {
          fprintf(stderr, "savename-collide: %s%s named %s, not %s\n",
                  afs.af.adr, afs.af.fil, afs.save, want);
          rc = 1;
        } else if (!hts_record_link(opt, afs.af.adr, afs.af.fil, afs.save, "",
                                    "", NULL)) {
          rc = 1;
        }
      }
    }
    /* an unrecorded run costs each later walk a probe per name in it */
    if (rc == 0 && hash.savename_probes - probes > (size_t) taken * 6) {
      fprintf(stderr,
              "savename-collide: %d names around INT_MAX took %lu probes\n",
              taken, (unsigned long) (hash.savename_probes - probes));
      rc = 1;
    }
    if (rc == 0)
      printf("savename-collide: %d names around INT_MAX, %lu probes\n", taken,
             (unsigned long) (hash.savename_probes - probes));
  }
  coucal_delete(&cache.cached_tests);
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  return rc;
}

/* Replays url_savename() calls and checks that each name is the one a walk
   name by name gives, whatever jumps earlier calls recorded. */
static int st_savename_sequence(httrackp *opt, int argc, char **argv) {
  /* A step "host path=name" names a link, "!host path name [fhost fpath]"
     records one as is, with an optional address it was redirected from, and
     "@N" switches the 8.3 mode. FLAGS hold the 8.3 mode | urlhack << 2. */
  static const struct {
    int flags;
    const char *const steps[10];
  } cases[] = {
      /* a -0 suffix walks from 1 */
      {0,
       {"example.com /A-0.html=example.com/A-0.html",
        "example.com /a-0.html=example.com/a-1.html",
        "example.com /a-0.HTML=example.com/a-2.HTML",
        "EXAMPLE.com /a-0.html=example.com/a-1.html"}},
      /* the same in ISO9660 names */
      {2,
       {"example.com /A-0.html=EXAMPLE_COM/A_0.HTM",
        "example.com /a-0.html=EXAMPLE_COM/A_1.HTM",
        "example.com /a-0.HTML=EXAMPLE_COM/A_2.HTM",
        "EXAMPLE.com /a-0.html=EXAMPLE_COM/A_1.HTM"}},
      /* a naming-mode switch keeps its own jump table */
      {0,
       {"x /ABCDEFGH.htm=x/ABCDEFGH.htm", "x /AbCdefgh.htm=x/AbCdefgh-2.htm",
        "x /ABcdefgh.htm=x/ABcdefgh-3.htm", "@1",
        "x /abcdefgh.htm=X/ABCDEF-2.HTM"}},
      /* a walk reaching INT_MAX records no jump over it */
      {2,
       {"example.com /a-2147483646.HTML=EXAMPLE_COM/A_2147483646.HTM",
        "Example.COM /a-2147483646.htm=EXAMPLE_COM/A_2147483647.HTM",
        "Example.COM /A-2147483646.HTML=EXAMPLE_COM/A_2147483647_2.HTM",
        "EXAMPLE.com /a-2147483646=EXAMPLE_COM/A_2147483647_3.HTM",
        "EXAMPLE.com /A-2147483646.HTML=EXAMPLE_COM/A_2147483647_2.HTM"}},
      /* a host that a second login strip changes keeps its name */
      {0, {"x@https:abc /a.html=abc/a.html", "x@https:abc /a.html=abc/a.html"}},
      {0,
       {"!x@https:abc /a.html abc/b.html", "x@https:abc /a.html=abc/b.html"}},
      /* the same with a "www." strip */
      {4,
       {"www.www.e /a.html=www.www.e/a.html",
        "www.www.e /a.html=www.www.e/a.html"}},
      /* and when it was redirected, with or without the trailing slash */
      {0,
       {"!new.com /b.html new.com/b.html x@https:abc /a.html",
        "x@https:abc /a.html=new.com/b.html"}},
      {0,
       {"!new.com /b.html new.com/b.html x@https:abc /a/",
        "x@https:abc /a=new.com/b.html"}},
      /* the first lookup finds a host in another case */
      {0,
       {"!example.com /a.html example.com/b.html",
        "EXAMPLE.com /a.html=example.com/b.html"}},
      {4,
       {"other.org /x.cgi=other.org/x.cgi",
        "wwW.OtheR.orG /x.cgi=other.org/x.cgi"}},
      /* and one with a login or "www." */
      {0,
       {"example.com /a.html=example.com/a.html",
        "u@EXAMPLE.com /a.html=example.com/a.html"}},
      {5,
       {"othER.org /x.cgi=OTHER_OR/X.CGI",
        "wwW.OtheR.orG /x.cgi=OTHER_OR/X.CGI"}},
  };

  const hts_savename_83 mode = opt->savename_83;
  const hts_boolean urlhack = opt->urlhack;
  size_t c, s;
  int rc = 0;

  StringCopy(opt->path_html_utf8, "");
  opt->savename_delayed = HTS_SAVENAME_DELAYED_NONE;
  for (c = 0; c < sizeof(cases) / sizeof(cases[0]) && rc == 0; c++) {
    cache_back cache;
    struct_back *sback = NULL;
    hash_struct hash;

    opt->savename_83 = (hts_savename_83) (cases[c].flags & 3);
    opt->urlhack = (cases[c].flags & 4) != 0;
    memset(&cache, 0, sizeof(cache));
    cache.hashtable = coucal_new(0);
    cache.cached_tests = coucal_new(0);
    coucal_value_is_malloc(cache.cached_tests, 1);
    st_mirror_wiring(opt, &sback, &hash, HTS_FALSE);
    assertf(
        hts_record_link(opt, "example.com", "/", "/dev/null", "", "", NULL));
    for (s = 0; s < 10 && cases[c].steps[s] != NULL && rc == 0; s++) {
      const char *const step = cases[c].steps[s];
      char adr[64], fil[64], name[64];
      lien_adrfilsave afs;
      lien_adrfil former;

      if (step[0] == '@') {
        opt->savename_83 = (hts_savename_83) (step[1] - '0');
        continue;
      }
      if (step[0] == '!') {
        char fadr[64] = "", ffil[64] = "";

        assertf(sscanf(step + 1, "%63s %63s %63s %63s %63s", adr, fil, name,
                       fadr, ffil) >= 3);
        assertf(hts_record_link(opt, adr, fil, name, fadr, ffil, NULL));
        continue;
      }
      assertf(sscanf(step, "%63s %63[^=]=%63s", adr, fil, name) == 3);
      memset(&afs, 0, sizeof(afs));
      memset(&former, 0, sizeof(former));
      strcpybuff(afs.af.adr, adr);
      strcpybuff(afs.af.fil, fil);
      assertf(url_savename(&afs, &former, "example.com", "/", opt, sback,
                           &cache, &hash, 1, 0, NULL) == 0);
      if (strcmp(afs.save, name) != 0) {
        fprintf(stderr,
                "savename-sequence: case %u step %u: %s%s named %s, not %s\n",
                (unsigned) c, (unsigned) s, adr, fil, afs.save, name);
        rc = 1;
      } else if (hash_read(&hash, afs.save, NULL, HASH_STRUCT_FILENAME) < 0) {
        assertf(hts_record_link(opt, adr, fil, afs.save, "", "", NULL));
      }
    }
    /* the first link holds index 0, and no table claims nothing */
    assertf(hts_savename_claimed(opt, "/dev/null"));
    coucal_delete(&cache.cached_tests);
    st_mirror_wiring_free(opt, &cache, &sback, &hash);
    assertf(!hts_savename_claimed(opt, "/dev/null"));
  }
  /* queued self-tests share this opt */
  opt->savename_83 = mode;
  opt->urlhack = urlhack;
  if (rc == 0)
    printf("savename-sequence: %u cases\n", (unsigned) c);
  return rc;
}

/* url_savename_addstr() takes attacker-controlled link text and must clip to
   the destination size it is handed, at every capacity (#1269). */
static int st_savename_addstr(httrackp *opt, int argc, char **argv) {
  static const struct {
    size_t dsize;
    const char *seed;
    const char *add;
    const char *want;
  } cases[] = {
      {8, "", "a\\b", "a\\b"},
      {8, "ab/", "cd", "ab/cd"},
      {8, "", "abcdefg", "abcdefg"}, /* exact fit, NUL on the last byte */
      {8, "", "abcdefgh", "abcdefg"},
      {8, "", "abcdefghijklmnop", "abcdefg"},
      {8, "ab", "\\\\\\\\\\\\\\\\", "ab\\\\\\\\\\"}, /* clip inside a '\' run */
      {8, "abcdefg", "xy", "abcdefg"},
      {1, "", "abc", ""},
      {2, "", "a\\c", "a"},
      {4, "abcdefghij", "xy", "abcdefghij"}, /* seed past dsize: left alone */
      {0, "abc", "xy", "abc"},
  };

  /* last entry is the naming path's own destination, sizeof(afs->save) */
  static const size_t bigcaps[] = {64, 255, HTS_URLMAXSIZE, HTS_URLMAXSIZE * 2};
  char buf[64];
  size_t k;
  int rc = 0;

  for (k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
    const size_t seedlen = strlen(cases[k].seed);
    /* the appender may write up to dsize, and never past a longer seed */
    const size_t guard =
        cases[k].dsize > seedlen + 1 ? cases[k].dsize : seedlen + 1;
    char label[64];

    snprintf(label, sizeof(label), "savename-addstr: '%s' at dsize %d",
             cases[k].add, (int) cases[k].dsize);
    memset(buf, ST_POISON, sizeof(buf));
    memcpy(buf, cases[k].seed, seedlen + 1);
    url_savename_addstr(hts_buf_at(buf, cases[k].dsize), cases[k].add);
    if (strcmp(buf, cases[k].want) != 0) {
      fprintf(stderr, "savename-addstr: '%s' + '%s' (%d) -> '%s' want '%s'\n",
              cases[k].seed, cases[k].add, (int) cases[k].dsize, buf,
              cases[k].want);
      rc = 1;
    }
    if (!st_poison_intact(label, buf, guard, sizeof(buf)))
      rc = 1;
  }

  /* Oversized buffers, so an unclipped append lands on poison rather than
     smashing the stack. */
  for (k = 0; k < sizeof(bigcaps) / sizeof(bigcaps[0]); k++) {
    const size_t dsize = bigcaps[k];
    char BIGSTK src[HTS_URLMAXSIZE * 4];
    char BIGSTK big[sizeof(src) + ST_SAVENAME_CANARY];
    char label[64];

    snprintf(label, sizeof(label), "savename-addstr: long link at dsize %d",
             (int) dsize);
    memset(big, ST_POISON, sizeof(big));
    big[0] = '\0';
    memset(src, 'a', sizeof(src) - 1);
    src[sizeof(src) - 1] = '\0';
    url_savename_addstr(hts_buf_at(big, dsize), src);
    if (strlen(big) != dsize - 1) {
      fprintf(stderr, "savename-addstr: dsize %d filled %d byte(s)\n",
              (int) dsize, (int) strlen(big));
      rc = 1;
    }
    if (!st_poison_intact(label, big, dsize, sizeof(big)))
      rc = 1;
  }

  printf("savename-addstr self-test %s\n", rc == 0 ? "OK" : "FAILED");
  return rc;
}

/* What gives way to the arriving tail is the middle, never the tail (#1269). */
static int st_savename_addtail(httrackp *opt, int argc, char **argv) {
  static const struct {
    size_t dsize;
    const char *seed;
    const char *sep;
    const char *add;
    const char *want;
  } cases[] = {
      {16, "/a/", "", "index.html", "/a/index.html"}, /* room to spare */
      {16, "/aaaaa/", "", "index.html", "/aaaaindex.html"},
      {8, "/ab/", ".", "gz", "/ab/.gz"},  /* exact fit, no byte given up */
      {8, "/abc/", ".", "gz", "/abc.gz"}, /* one byte of middle gives way */
      {8, "abcdefg", "", "xy", "abcdexy"},
      {8, "abcdefg", ".", "html", "ab.html"}, /* the tail arrives whole */
      {8, "", ".", "html", ".html"},
      {6, "abc", ".", "html", ".html"}, /* the middle can give way entirely */
      {5, "abc", ".", "html", "abc"},   /* tail alone fills dsize: no-op */
      {0, "abc", "", "x", "abc"},
      /* the cut lands inside a 3-byte character and backs off it */
      {8, "a\342\202\254b", ".", "html", "a.html"},
      {10, "a\342\202\254b", ".", "html",
       "a\342\202\254.html"}, /* cut on a lead byte */
      {8, "\360\237\230\200x", ".", "gz",
       "\360\237\230\200.gz"},                    /* 4-byte kept */
      {7, "\360\237\230\200x", ".", "gz", ".gz"}, /* 4-byte cut away whole */
  };

  char buf[64];
  size_t k;
  int rc = 0;

  for (k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
    const size_t seedlen = strlen(cases[k].seed);
    const size_t guard =
        cases[k].dsize > seedlen + 1 ? cases[k].dsize : seedlen + 1;
    char label[64];

    snprintf(label, sizeof(label), "savename-addtail: '%s%s' at dsize %d",
             cases[k].sep, cases[k].add, (int) cases[k].dsize);
    memset(buf, ST_POISON, sizeof(buf));
    memcpy(buf, cases[k].seed, seedlen + 1);
    url_savename_addtail(hts_buf_at(buf, cases[k].dsize), cases[k].sep,
                         cases[k].add);
    if (strcmp(buf, cases[k].want) != 0) {
      fprintf(stderr,
              "savename-addtail: '%s' + '%s%s' (%d) -> '%s' want '%s'\n",
              cases[k].seed, cases[k].sep, cases[k].add, (int) cases[k].dsize,
              buf, cases[k].want);
      rc = 1;
    }
    if (!st_poison_intact(label, buf, guard, sizeof(buf)))
      rc = 1;
  }

  /* A link filling the whole buffer still gets its extension. */
  {
    char BIGSTK big[HTS_URLMAXSIZE * 2 + ST_SAVENAME_CANARY];
    const size_t dsize = HTS_URLMAXSIZE * 2;

    memset(big, ST_POISON, sizeof(big));
    memset(big, 'a', dsize - 1);
    big[dsize - 1] = '\0';
    url_savename_addtail(hts_buf_at(big, dsize), ".", "html");
    if (strlen(big) != dsize - 1 ||
        strcmp(big + dsize - 1 - strlen(".html"), ".html") != 0) {
      fprintf(stderr,
              "savename-addtail: full buffer kept %d byte(s), no .html\n",
              (int) strlen(big));
      rc = 1;
    }
    if (!st_poison_intact("savename-addtail: full buffer", big, dsize,
                          sizeof(big)))
      rc = 1;
  }

  /* The .test's pads depend on this size, so it reds when the size moves. */
  printf("savename-addtail self-test %s, save %d bytes\n",
         rc == 0 ? "OK" : "FAILED", (int) (HTS_URLMAXSIZE * 2));
  return rc;
}

/* --strip-query: resolver + fil_normalized_filtered, end to end. */
static int st_stripquery(httrackp *opt, int argc, char **argv) {
  char dest[1024], keys[256], ref[1024];
  const char *k;

  /* empty rules == plain fil_normalized */
  assertf(hts_query_strip_keys(NULL, "h.com", "/p?a=1", HTS_BUF(keys)) == NULL);
  assertf(hts_query_strip_keys("", "h.com", "/p?a=1", HTS_BUF(keys)) == NULL);
  assertf(strcmp(fil_normalized_filtered("/p?b=2&a=1", dest, NULL),
                 fil_normalized("/p?b=2&a=1", ref)) == 0);

  /* bare form (*=keys): strip the key everywhere, keep+sort the rest */
  k = hts_query_strip_keys("sid", "any.com", "/p?b=2&sid=x&a=1", HTS_BUF(keys));
  assertf(k != NULL && strcmp(k, "sid") == 0);
  assertf(strcmp(fil_normalized_filtered("/p?b=2&sid=x&a=1", dest, k),
                 "/p?a=1&b=2") == 0);

  /* reordered variant + an extra stripped key == the clean URL */
  assertf(strcmp(fil_normalized_filtered("/p?sid=y&a=1&b=2", dest, "sid"),
                 fil_normalized("/p?a=1&b=2", ref)) == 0);

  /* host pattern matches only that host, incl. its www-normalized forms */
  assertf(hts_query_strip_keys("ex.com/*=utm", "other.com", "/p?utm=1",
                               HTS_BUF(keys)) == NULL);
  assertf(hts_query_strip_keys("ex.com/*=utm", "ex.com", "/p?utm=1",
                               HTS_BUF(keys)) != NULL);
  assertf(hts_query_strip_keys("ex.com/*=utm", "www.ex.com", "/p?utm=1",
                               HTS_BUF(keys)) != NULL);
  assertf(hts_query_strip_keys("ex.com/*=utm", "http://www-3.ex.com",
                               "/p?utm=1", HTS_BUF(keys)) != NULL);

  /* last match wins, wholesale: host rule overrides global, no union */
  k = hts_query_strip_keys("*=sid\nex.com/*=utm", "ex.com",
                           "/p?sid=1&utm=2&a=3", HTS_BUF(keys));
  assertf(k != NULL && strcmp(k, "utm") == 0);
  assertf(strcmp(fil_normalized_filtered("/p?sid=1&utm=2&a=3", dest, k),
                 "/p?a=3&sid=1") == 0);
  k = hts_query_strip_keys("*=sid\nex.com/*=utm", "z.com", "/p?sid=1&a=3",
                           HTS_BUF(keys));
  assertf(k != NULL && strcmp(k, "sid") == 0);

  /* whole-key match, not prefix: "utm" must not strip utm_source */
  assertf(strcmp(fil_normalized_filtered("/p?utm_source=x&a=1", dest, "utm"),
                 "/p?a=1&utm_source=x") == 0);

  /* "*" drops every param; a fully-stripped single-arg query loses its '?' */
  assertf(strcmp(fil_normalized_filtered("/p?a=1&b=2", dest, "*"), "/p") == 0);
  assertf(strcmp(fil_normalized_filtered("/p?utm=1", dest, "utm"), "/p") == 0);

  /* an empty field is not a param, so a query holding only one keeps its '?' */
  assertf(strcmp(fil_normalized_filtered("/d//p?", dest, "a"), "/d/p?") == 0);
  /* the kept query must re-normalize to itself, or two spellings of one URL
     stop deduping */
  assertf(strcmp(fil_normalized_filtered("/p?a=1&&b=2", dest, "a"),
                 "/p?&b=2") == 0);
  assertf(strcmp(fil_normalized_filtered("/p?b=2&", dest, "z"), "/p?&b=2") ==
          0);

  /* degenerate forms a=, b, c== (key 'c'); strip c keeps a= and b */
  assertf(strcmp(fil_normalized_filtered("/p?a=&b&c==", dest, "c"),
                 "/p?a=&b") == 0);
  /* short key must not strip a longer one: 'c' must not touch 'cc' */
  assertf(strcmp(fil_normalized_filtered("/p?cc=1&c=2", dest, "c"),
                 "/p?cc=1") == 0);

  /* repeated key: every occurrence is stripped, not just the first */
  assertf(
      strcmp(fil_normalized_filtered("/p?foo=42&bar=13&foo=43", dest, "foo"),
             "/p?bar=13") == 0);
  /* repeated key mixing missing/empty values */
  assertf(
      strcmp(fil_normalized_filtered("/p?foo&bar=13&foo=42&foo=", dest, "foo"),
             "/p?bar=13") == 0);
  /* repeated key kept (no match): all occurrences retained, then sorted */
  assertf(strcmp(fil_normalized_filtered("/p?foo=42&bar=13&foo=43", dest, "z"),
                 "/p?bar=13&foo=42&foo=43") == 0);

  /* value containing '=': the key is only the part before the first '='. Strip
     'foo' drops "foo=42=17" whole; the '=' in the value is not a delimiter. */
  assertf(strcmp(fil_normalized_filtered("/p?foo=42=17&bar=", dest, "foo"),
                 "/p?bar=") == 0);
  /* keeping it preserves the embedded '=' verbatim */
  assertf(strcmp(fil_normalized_filtered("/p?foo=42=17&bar=", dest, "bar"),
                 "/p?foo=42=17") == 0);
  /* a value segment is not a key: stripping "42" must not touch foo=42=17 */
  assertf(strcmp(fil_normalized_filtered("/p?foo=42=17", dest, "42"),
                 "/p?foo=42=17") == 0);

  /* Idempotency: the read path re-normalizes an already-normalized fil, so the
     result must be a fixpoint or dedup misses (catches a dropped empty/trailing
     arg like "?&&", "a&"). */
  {
    static const char *const qs[] = {"/p?a=&b&c==",
                                     "/p?a&&b",
                                     "/p?&a",
                                     "/p?a&",
                                     "/p?",
                                     "/p?=v",
                                     "/p?&&",
                                     "/p?b=2&a=1",
                                     "/p?utm=x&",
                                     "/p?&utm=x",
                                     "/p?foo=42&bar=13&foo=43",
                                     "/p?foo&bar=13&foo=42&foo=",
                                     "/p?foo=42=17&bar="};
    static const char *const strips[] = {NULL, "z", "utm", "*", "a", "foo"};
    char once[1024], twice[1024];
    size_t i, j;

    for (i = 0; i < sizeof(qs) / sizeof(qs[0]); i++) {
      for (j = 0; j < sizeof(strips) / sizeof(strips[0]); j++) {
        fil_normalized_filtered(qs[i], once, strips[j]);
        fil_normalized_filtered(once, twice, strips[j]);
        assertf(strcmp(once, twice) == 0);
      }
    }
  }

  printf("strip-query self-test OK\n");
  return 0;
}

/* -%u url-hack split (#271): each sub-flag must toggle independently. */
static int st_urlhack(httrackp *opt, int argc, char **argv) {
  /* urlhack on, no opt-outs: www, // and query order all collapse */
  opt->urlhack = HTS_TRUE;
  opt->no_www_dedup = opt->no_slash_dedup = opt->no_query_dedup = HTS_FALSE;
  assertf(hash_url_equals(opt, "www.foo.com", "/a", "foo.com", "/a"));
  assertf(hash_url_equals(opt, "foo.com", "/a//b", "foo.com", "/a/b"));
  assertf(
      hash_url_equals(opt, "foo.com", "/p?b=2&a=1", "foo.com", "/p?a=1&b=2"));

  /* a www label directly under a public suffix names a distinct site */
  assertf(hash_url_equals(opt, "www-4.foo.com", "/a", "WWW.foo.com", "/a"));
  assertf(hash_url_equals(opt, "www2.foo.co.uk:8080", "/a", "foo.co.uk:8080",
                          "/a"));
  assertf(hash_url_equals(opt, "www.foo.com.", "/a", "foo.com.", "/a"));
  assertf(!hash_url_equals(opt, "www12.com", "/a", "www34.com", "/a"));
  assertf(strcmp(jump_normalized_const("www.foo.com/x"), "foo.com/x") == 0);
  assertf(strcmp(jump_normalized_const("www.github.io/x"), "www.github.io/x") ==
          0);
  assertf(strcmp(jump_normalized_const("www.github.io?x"), "www.github.io?x") ==
          0);
  {
    char lng[4 + 2 * 149 + 4];
    int i;

    // a host longer than DNS allows keeps its www
    strcpybuff(lng, "www.");
    for (i = 0; i < 149; i++)
      strcatbuff(lng, "a.");
    strcatbuff(lng, "com");
    assertf(!hash_url_equals(opt, lng, "/a", lng + 4, "/a"));
  }
  assertf(!hash_url_equals(opt, "www.co.uk.", "/a", "www2.co.uk.", "/a"));
  assertf(!hash_url_equals(opt, "www-1.s3.amazonaws.com", "/a",
                           "s3.amazonaws.com", "/a"));
  assertf(!hash_url_equals(opt, "www.github.io:8080", "/a", "github.io:8080",
                           "/a"));
  assertf(!hash_url_equals(opt, "WWW.GitHub.IO", "/a", "github.io", "/a"));

  /* keep-www-prefix: host off; // and query still collapse */
  opt->no_www_dedup = HTS_TRUE;
  assertf(!hash_url_equals(opt, "www.foo.com", "/a", "foo.com", "/a"));
  assertf(hash_url_equals(opt, "foo.com", "/a//b", "foo.com", "/a/b"));
  assertf(
      hash_url_equals(opt, "foo.com", "/p?b=2&a=1", "foo.com", "/p?a=1&b=2"));
  opt->no_www_dedup = HTS_FALSE;

  /* keep-double-slashes: // significant; www, query order still collapse */
  opt->no_slash_dedup = HTS_TRUE;
  assertf(!hash_url_equals(opt, "foo.com", "/a//b", "foo.com", "/a/b"));
  assertf(hash_url_equals(opt, "www.foo.com", "/a", "foo.com", "/a"));
  assertf(
      hash_url_equals(opt, "foo.com", "/p?b=2&a=1", "foo.com", "/p?a=1&b=2"));
  opt->no_slash_dedup = HTS_FALSE;

  /* keep-query-order: query order significant; www and // still collapse */
  opt->no_query_dedup = HTS_TRUE;
  assertf(
      !hash_url_equals(opt, "foo.com", "/p?b=2&a=1", "foo.com", "/p?a=1&b=2"));
  assertf(hash_url_equals(opt, "www.foo.com", "/a", "foo.com", "/a"));
  assertf(hash_url_equals(opt, "foo.com", "/a//b", "foo.com", "/a/b"));
  opt->no_query_dedup = HTS_FALSE;

  /* all opt-outs == urlhack off entirely */
  opt->no_www_dedup = opt->no_slash_dedup = opt->no_query_dedup = HTS_TRUE;
  assertf(!hash_url_equals(opt, "www.foo.com", "/a", "foo.com", "/a"));
  assertf(!hash_url_equals(opt, "foo.com", "/a//b", "foo.com", "/a/b"));
  assertf(
      !hash_url_equals(opt, "foo.com", "/p?b=2&a=1", "foo.com", "/p?a=1&b=2"));
  opt->urlhack = HTS_FALSE;
  opt->no_www_dedup = opt->no_slash_dedup = opt->no_query_dedup = HTS_FALSE;
  assertf(!hash_url_equals(opt, "www.foo.com", "/a", "foo.com", "/a"));
  assertf(!hash_url_equals(opt, "foo.com", "/a//b", "foo.com", "/a/b"));
  printf("urlhack self-test OK\n");
  return 0;
}

/* Are ADRA/FILA and ADRB/FILB one link, by compare and by hash alike? */
static hts_boolean tls_split_same(httrackp *opt, const char *adra,
                                  const char *fila, const char *adrb,
                                  const char *filb) {
  char ka[HTS_URLMAXSIZE * 2], kb[HTS_URLMAXSIZE * 2];
  hash_struct hash;
  hts_boolean eq;
  coucal_hashkeys ha, hb;

  hash_init(opt, &hash, opt->urlhack);
  eq = hash_url_equals_in(&hash, adra, fila, adrb, filb);
  ha = hash_url_hashes(&hash, adra, fila, HTS_BUF(ka));
  hb = hash_url_hashes(&hash, adrb, filb, HTS_BUF(kb));
  hash_free(&hash);
  /* unequal links may share a hash, but only by chance */
  assertf(eq == (ha.hash1 == hb.hash1 && ha.hash2 == hb.hash2));
  return eq;
}

/* --check-cert keeps an https link apart from its http and ftp twins. */
static int st_tlssplit(httrackp *opt, int argc, char **argv) {
  int pass;

  opt->urlhack = HTS_TRUE;
  /* by default the scheme is not part of the link */
  opt->check_cert = HTS_DEFAULT;
  assertf(tls_split_same(opt, "https://foo.com", "/a.js", "foo.com", "/a.js"));
  assertf(tls_split_same(opt, "https://foo.com", "/a.js", "ftp://foo.com",
                         "/a.js"));
  opt->check_cert = HTS_FALSE;
  assertf(tls_split_same(opt, "https://foo.com", "/a.js", "foo.com", "/a.js"));
  /* the second pass runs the alias and strip-key path of the compare */
  for (pass = 0; pass < 2; pass++) {
    opt->check_cert = HTS_TRUE;
    if (pass == 1) {
      StringCopy(opt->host_alias, "b.com=foo.com");
      StringCopy(opt->strip_query, "utm");
    }
    assertf(
        !tls_split_same(opt, "https://foo.com", "/a.js", "foo.com", "/a.js"));
    assertf(!tls_split_same(opt, "foo.com:8443", "/a.js",
                            "https://foo.com:8443", "/a.js"));
    assertf(!tls_split_same(opt, "https://foo.com", "/a.js", "ftp://foo.com",
                            "/a.js"));
    assertf(!tls_split_same(opt, "https://www.foo.com", "/a.js", "foo.com",
                            "/a.js"));
    /* https spellings still merge, and so do http and ftp */
    assertf(tls_split_same(opt, "HTTPS://foo.com", "/a.js", "https://FOO.com",
                           "/a.js"));
    assertf(tls_split_same(opt, "https://www.foo.com", "/a.js",
                           "https://foo.com", "/a.js"));
    assertf(tls_split_same(opt, "foo.com", "/a.js", "ftp://foo.com", "/a.js"));
    assertf(tls_split_same(opt, "http://foo.com", "/a.js", "foo.com", "/a.js"));
    /* the login is still not part of the link */
    assertf(tls_split_same(opt, "https://u:p@foo.com", "/a.js",
                           "https://foo.com", "/a.js"));
  }
  /* aliases fold across hosts, never across schemes */
  opt->check_cert = HTS_TRUE;
  StringCopy(opt->host_alias, "b.com=foo.com");
  StringCopy(opt->strip_query, "utm");
  assertf(tls_split_same(opt, "https://b.com", "/a.js?utm=1", "https://foo.com",
                         "/a.js"));
  assertf(!tls_split_same(opt, "https://b.com", "/a.js", "foo.com", "/a.js"));
  assertf(!tls_split_same(opt, "b.com", "/a.js", "https://foo.com", "/a.js"));
  /* the link's own scheme picks the transport, not the one an alias names */
  StringCopy(opt->host_alias, "b.com=https://foo.com");
  assertf(!tls_split_same(opt, "b.com", "/a.js", "https://foo.com", "/a.js"));
  assertf(tls_split_same(opt, "b.com", "/a.js", "foo.com", "/a.js"));
  printf("tlssplit self-test OK\n");
  return 0;
}

/* --host-alias (#16) resolves rules and feeds the dedup key. */
static int st_hostalias(httrackp *opt, int argc, char **argv) {
  char dest[HTS_URLMAXSIZE * 2];
  /* two rules, three aliases of a.com */
  static const char *const rules = "b.com=a.com\nc.com,d.com=a.com";

  /* nothing declared, or nothing matching: the host is left alone */
  assertf(hts_host_alias(NULL, "b.com", HTS_TRUE, HTS_BUF(dest)) == NULL);
  assertf(hts_host_alias("", "b.com", HTS_TRUE, HTS_BUF(dest)) == NULL);
  assertf(hts_host_alias(rules, "other.com", HTS_TRUE, HTS_BUF(dest)) == NULL);
  /* a rule mapping a host to itself is a no-op, not a rewrite */
  assertf(hts_host_alias("a.com=a.com", "a.com", HTS_TRUE, HTS_BUF(dest)) ==
          NULL);

  /* exact, comma-list and glob aliases */
  assertf(strcmp(hts_host_alias(rules, "b.com", HTS_TRUE, HTS_BUF(dest)),
                 "a.com") == 0);
  assertf(strcmp(hts_host_alias(rules, "d.com", HTS_TRUE, HTS_BUF(dest)),
                 "a.com") == 0);
  assertf(strcmp(hts_host_alias("*.cdn.b.com=a.com", "img.cdn.b.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "a.com") == 0);
  /* hosts compare case-insensitively, like the filters */
  assertf(strcmp(hts_host_alias(rules, "B.CoM", HTS_TRUE, HTS_BUF(dest)),
                 "a.com") == 0);
  /* the port is part of the matched host */
  assertf(strcmp(hts_host_alias("b.com:8080=a.com:80", "b.com:8080", HTS_TRUE,
                                HTS_BUF(dest)),
                 "a.com:80") == 0);
  assertf(hts_host_alias("b.com:8080=a.com", "b.com", HTS_TRUE,
                         HTS_BUF(dest)) == NULL);
  /* a stored http login may start with a scheme word */
  assertf(strcmp(hts_host_alias("http://b.com=a.com", "https:x@b.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "https:x@a.com") == 0);
  assertf(strcmp(hts_host_alias("b.com=https://a.com", "https:x@b.com",
                                HTS_TRUE, HTS_BUF(dest)),
                 "https://https:x@a.com") == 0);
  /* last match wins */
  assertf(strcmp(hts_host_alias("b.com=a.com\nb.com=z.com", "b.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "z.com") == 0);
  /* A bare-host rule covers its www. forms unless --no-www-dedup is set. */
  assertf(strcmp(hts_host_alias(rules, "www.b.com", HTS_TRUE, HTS_BUF(dest)),
                 "a.com") == 0);
  assertf(strcmp(hts_host_alias(rules, "www-42.b.com", HTS_TRUE, HTS_BUF(dest)),
                 "a.com") == 0);
  assertf(hts_host_alias(rules, "www.b.com", HTS_FALSE, HTS_BUF(dest)) == NULL);
  assertf(strcmp(hts_host_alias(rules, "b.com", HTS_FALSE, HTS_BUF(dest)),
                 "a.com") == 0);
  /* Under the collapse a rule may spell either form of its alias and both names
     fold, so naming www.b.com cannot split the pair -%u had merged. */
  assertf(strcmp(hts_host_alias("www.b.com=a.com", "www.b.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "a.com") == 0);
  assertf(strcmp(hts_host_alias("www.b.com=a.com", "b.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "a.com") == 0);
  /* under a public suffix the www name is a host apart, in rule and in link */
  assertf(strcmp(hts_host_alias("www.github.io=a.com", "www.github.io",
                                HTS_TRUE, HTS_BUF(dest)),
                 "a.com") == 0);
  assertf(hts_host_alias("www.github.io=a.com", "github.io", HTS_TRUE,
                         HTS_BUF(dest)) == NULL);
  assertf(hts_host_alias("github.io=a.com", "www-2.github.io", HTS_TRUE,
                         HTS_BUF(dest)) == NULL);
  /* a glob rule still drops its www */
  assertf(strcmp(hts_host_alias("www.*=a.com", "www.b.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "a.com") == 0);
  assertf(strcmp(hts_host_alias("www.github.*=a.com", "www.github.io", HTS_TRUE,
                                HTS_BUF(dest)),
                 "a.com") == 0);
  /* with the collapse off the two names are distinct, and so are the rules */
  assertf(strcmp(hts_host_alias("www.b.com=a.com", "www.b.com", HTS_FALSE,
                                HTS_BUF(dest)),
                 "a.com") == 0);
  assertf(hts_host_alias("www.b.com=a.com", "b.com", HTS_FALSE,
                         HTS_BUF(dest)) == NULL);

  /* scheme and credentials survive, only the host is replaced */
  assertf(
      strcmp(hts_host_alias(rules, "https://b.com", HTS_TRUE, HTS_BUF(dest)),
             "https://a.com") == 0);
  assertf(strcmp(hts_host_alias(rules, "http://user:pw@b.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "http://user:pw@a.com") == 0);

  assertf(strcmp(hts_host_alias(rules, "ftp://b.com", HTS_TRUE, HTS_BUF(dest)),
                 "ftp://a.com") == 0);
  assertf(
      strcmp(hts_host_alias("b.com:8080=a.com:80", "https://user:pw@b.com:8080",
                            HTS_TRUE, HTS_BUF(dest)),
             "https://user:pw@a.com:80") == 0);
  /* An alias-side scheme narrows the match to it; a canonical-side scheme
     replaces the link's, for a host that speaks one scheme only. */
  assertf(strcmp(hts_host_alias("b.com=https://a.com", "http://b.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "https://a.com") == 0);
  assertf(strcmp(hts_host_alias("b.com=HTTPS://a.com", "b.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "https://a.com") == 0);
  assertf(strcmp(hts_host_alias("c.com=b.com\nb.com=HTTPS://a.com", "c.com",
                                HTS_TRUE, HTS_BUF(dest)),
                 "https://a.com") == 0);
  assertf(strcmp(hts_host_alias("https://www.foo.com=ftp://ftp.foo.com",
                                "https://www.foo.com", HTS_TRUE, HTS_BUF(dest)),
                 "ftp://ftp.foo.com") == 0);
  assertf(hts_host_alias("https://www.foo.com=ftp://ftp.foo.com",
                         "http://www.foo.com", HTS_TRUE,
                         HTS_BUF(dest)) == NULL);
  /* a rule without a scheme still matches whichever scheme the link uses */
  assertf(strcmp(hts_host_alias(rules, "ftp://b.com", HTS_TRUE, HTS_BUF(dest)),
                 "ftp://a.com") == 0);
  /* credentials are the link's, whichever side names the scheme */
  assertf(strcmp(hts_host_alias("b.com=ftp://a.com", "http://user:pw@b.com",
                                HTS_TRUE, HTS_BUF(dest)),
                 "ftp://user:pw@a.com") == 0);
  /* A plain-http address carries no scheme, so http:// has to be spelled out
     for the rule to reach it: naming the default scheme must not be dead. */
  assertf(strcmp(hts_host_alias("http://b.com=a.com", "b.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "a.com") == 0);
  assertf(hts_host_alias("http://b.com=a.com", "https://b.com", HTS_TRUE,
                         HTS_BUF(dest)) == NULL);
  /* a scheme named mid-chain stays in effect: the hop after it names none, and
     dropping back to the link's would undo the reachability the rule bought */
  assertf(strcmp(hts_host_alias("a.com=https://b.com\nb.com=c.com",
                                "http://a.com", HTS_TRUE, HTS_BUF(dest)),
                 "https://c.com") == 0);
  /* the spaces a user leaves around a token are not part of the host */
  assertf(hts_host_alias_rule_ok("b.com = a.com"));
  assertf(strcmp(hts_host_alias("b.com = a.com", "http://b.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "http://a.com") == 0);
  assertf(strcmp(hts_host_alias("b.com\t=\ta.com", "http://b.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "http://a.com") == 0);
  /* a pattern naming no scheme is matched against the bare host, not the URL */
  assertf(hts_host_alias("http*=x.com", "http://b.com", HTS_TRUE,
                         HTS_BUF(dest)) == NULL);
  /* the "//host" form names a host, and a glob may stand where a scheme goes */
  assertf(strcmp(hts_host_alias("//b.com=a.com", "http://b.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "http://a.com") == 0);
  assertf(hts_host_alias_rule_ok("*://b.com=a.com"));
  assertf(strcmp(hts_host_alias("*://b.com=a.com", "ftp://b.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "ftp://a.com") == 0);
  /* an IPv6 literal is a host; a scheme with none behind it is not, nor is the
     engine's own pseudo-host */
  assertf(hts_host_alias_rule_ok("b.com=[::1]"));
  assertf(hts_host_alias_rule_ok("b.com=[::1]:8080"));
  assertf(!hts_host_alias_rule_ok("b.com=https://"));
  assertf(!hts_host_alias_rule_ok("b.com=///"));
  assertf(!hts_host_alias_rule_ok("b.com=primary"));
  assertf(hts_host_alias("b.com=///", "http://b.com", HTS_TRUE,
                         HTS_BUF(dest)) == NULL);
  /* a run of trailing slashes is stripped by both the check and the fold */
  assertf(hts_host_alias_rule_ok("b.com//=a.com//"));
  /* a canonical with a trailing slash must still end the chain */
  assertf(strcmp(hts_host_alias("*=a.com/", "http://b.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "http://a.com") == 0);
  /* Rule credentials are refused or dropped, because each re-fold would
     prepend them to the link's again. */
  assertf(!hts_host_alias_rule_ok("a.com=user:pw@a.com"));
  assertf(
      strcmp(hts_host_alias("*=u:p@b.com", "z.com", HTS_TRUE, HTS_BUF(dest)),
             "b.com") == 0);
  assertf(hts_host_alias("*=u:p@b.com", "b.com", HTS_TRUE, HTS_BUF(dest)) ==
          NULL);
  assertf(strcmp(hts_host_alias("*=u:p@b.com", "http://user:pw@z.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "http://user:pw@b.com") == 0);
  /* a trailing slash is not a path */
  assertf(strcmp(hts_host_alias("b.com/=https://a.com/", "http://b.com",
                                HTS_TRUE, HTS_BUF(dest)),
                 "https://a.com") == 0);
  /* every scheme of one host is one site to the scope test */
  assertf(hts_host_same_alias(rules, "ftp://b.com", "https://a.com", HTS_TRUE));

  /* engine pseudo-hosts survive a catch-all rule */
  assertf(hts_host_alias("*=a.com", "primary", HTS_TRUE, HTS_BUF(dest)) ==
          NULL);
  assertf(hts_host_alias("*=a.com", "file://", HTS_TRUE, HTS_BUF(dest)) ==
          NULL);
  assertf(hts_host_alias("*=a.com", "", HTS_TRUE, HTS_BUF(dest)) == NULL);
  /* control: the catch-all does rewrite a real host */
  assertf(strcmp(hts_host_alias("*=a.com", "b.com", HTS_TRUE, HTS_BUF(dest)),
                 "a.com") == 0);

  /* A chain resolves to its end, because url_savename re-keys from there. */
  {
    static const char *const chain = "a.com=b.com\nb.com=c.com";
    /* the www form of a canonical is a chain that does not look like one */
    static const char *const wwwchain = "b.com=www.c.com\nc.com=d.com";
    char again[HTS_URLMAXSIZE * 2], looping[HTS_URLMAXSIZE * 2];

    assertf(strcmp(hts_host_alias(chain, "a.com", HTS_TRUE, HTS_BUF(dest)),
                   "c.com") == 0);
    assertf(hts_host_alias(chain, dest, HTS_TRUE, HTS_BUF(again)) == NULL);
    assertf(strcmp(hts_host_alias(wwwchain, "b.com", HTS_TRUE, HTS_BUF(dest)),
                   "d.com") == 0);
    assertf(hts_host_alias(wwwchain, dest, HTS_TRUE, HTS_BUF(again)) == NULL);
    assertf(hts_host_alias_looping(chain, HTS_TRUE, HTS_BUF(looping)) == NULL);
    assertf(hts_host_alias_looping(rules, HTS_TRUE, HTS_BUF(looping)) == NULL);

    /* rules pointing in a circle name no canonical host: leave them alone */
    {
      static const char *const loop = "a.com=b.com\nb.com=a.com";

      assertf(hts_host_alias(loop, "a.com", HTS_TRUE, HTS_BUF(dest)) == NULL);
      assertf(hts_host_alias(loop, "b.com", HTS_TRUE, HTS_BUF(dest)) == NULL);
      assertf(strcmp(hts_host_alias_looping(loop, HTS_TRUE, HTS_BUF(looping)),
                     "b.com") == 0);
    }
  }

  /* alias lists tolerate the spaces a user writes after the commas */
  assertf(strcmp(hts_host_alias("b.com, c.com =a.com", "c.com", HTS_TRUE,
                                HTS_BUF(dest)),
                 "a.com") == 0);

  /* a canonical host that would not fit leaves the URL alone: never a
     truncated (and therefore wrong) hostname */
  {
    char small[5]; /* "a.com" needs 6 with its terminator */

    assertf(hts_host_alias(rules, "b.com", HTS_TRUE, HTS_BUF(small)) == NULL);
    assertf(hts_host_alias(rules, "https://b.com", HTS_TRUE, HTS_BUF(small)) ==
            NULL);
    /* control: one more byte and it fits */
    assertf(strcmp(hts_host_alias(rules, "b.com", HTS_TRUE, HTS_BUF_N(dest, 6)),
                   "a.com") == 0);
  }
  /* "http://" plus a 2040-byte host is the longest subject fullsubj holds */
  {
    char host[2042];

    memset(host, 'b', 2041);
    host[2041] = '\0';
    assertf(hts_host_alias("*=a.com", host, HTS_TRUE, HTS_BUF(dest)) == NULL);
    host[2040] = '\0';
    assertf(strcmp(hts_host_alias("*=a.com", host, HTS_TRUE, HTS_BUF(dest)),
                   "a.com") == 0);
  }

  /* malformed rules are ignored... */
  assertf(hts_host_alias("b.com", "b.com", HTS_TRUE, HTS_BUF(dest)) == NULL);
  assertf(hts_host_alias("=a.com", "b.com", HTS_TRUE, HTS_BUF(dest)) == NULL);
  assertf(hts_host_alias("b.com=", "b.com", HTS_TRUE, HTS_BUF(dest)) == NULL);
  /* ...and the command line refuses them up front */
  assertf(hts_host_alias_rule_ok("b.com,c.com=a.com"));
  assertf(hts_host_alias_rule_ok("*.b.com=a.com:8080"));
  assertf(!hts_host_alias_rule_ok(NULL));
  assertf(!hts_host_alias_rule_ok("b.com"));
  assertf(!hts_host_alias_rule_ok("=a.com"));
  assertf(!hts_host_alias_rule_ok("b.com="));
  assertf(!hts_host_alias_rule_ok("b.com=a.com,z.com"));
  assertf(!hts_host_alias_rule_ok("b.com=*.a.com"));
  assertf(!hts_host_alias_rule_ok("b.com=a com"));
  assertf(!hts_host_alias_rule_ok("b.com=a.com#x"));
  /* a scheme is part of an address, a path is not */
  assertf(hts_host_alias_rule_ok("https://www.foo.com=ftp://ftp.foo.com"));
  assertf(hts_host_alias_rule_ok("https://www.foo.com/=ftp://ftp.foo.com/"));
  assertf(
      !hts_host_alias_rule_ok("https://www.foo.com/=ftp://ftp.foo.com/pub/"));
  assertf(!hts_host_alias_rule_ok("https://www.foo.com/a=ftp://ftp.foo.com"));
  assertf(!hts_host_alias_rule_ok("a.com,b.com/deep=c.com"));
  assertf(!hts_host_alias_rule_ok("b.com=http://a.com/x"));
  /* a control byte, or a scheme the fold cannot parse, lands in the host */
  assertf(!hts_host_alias_rule_ok("b.com=a.com\nc.com"));
  assertf(!hts_host_alias_rule_ok("b.com\nc.com=a.com"));
  assertf(!hts_host_alias_rule_ok("b.com=a.com\n"));
  assertf(!hts_host_alias_rule_ok("\nb.com=a.com"));
  assertf(!hts_host_alias_rule_ok("b.com=a.com\r"));
  assertf(!hts_host_alias_rule_ok("b.com=a.com\v"));
  assertf(!hts_host_alias_rule_ok("b.com=a.com\f"));
  assertf(!hts_host_alias_rule_ok("b.com=a\x7f.com"));
  assertf(!hts_host_alias_rule_ok("b\v.com=a.com"));
  /* a high byte is a host in some local charset, not a control byte */
  assertf(hts_host_alias_rule_ok("caf\xe9.example.com=h\xf4tel.example.com"));
  /* an alias may lead with '-': why case 'C' carries no dash guard (#1179) */
  assertf(hts_host_alias_rule_ok("-legacy.example.com=example.com"));
  assertf(!hts_host_alias_rule_ok("b.com=x://a.com"));
  assertf(!hts_host_alias_rule_ok("b.com=a.com://c.com"));
  assertf(hts_host_alias_rule_ok("b.com=ftp://a.com"));
  assertf(hts_host_alias_rule_ok("*://b.com=a.com"));

  /* the same-address test the wizard uses to decide scope */
  assertf(hts_host_same_alias(rules, "b.com", "a.com", HTS_TRUE));
  assertf(
      hts_host_same_alias(rules, "https://b.com", "http://a.com", HTS_TRUE));
  assertf(hts_host_same_alias(rules, "b.com", "d.com",
                              HTS_TRUE)); /* two aliases of one */
  assertf(!hts_host_same_alias(rules, "b.com", "other.com", HTS_TRUE));
  assertf(!hts_host_same_alias(rules, "other.com", "elsewhere.com", HTS_TRUE));
  /* no rules: the caller's own exact compare decides, not this one */
  assertf(!hts_host_same_alias(NULL, "b.com", "b.com", HTS_TRUE));

  StringCopy(opt->host_alias, rules);

  /* the in-place fold every link goes through before it is probed and fetched
   */
  {
    lien_adrfil af;

    memset(&af, 0, sizeof(af));
    strcpybuff(af.adr, "https://b.com");
    strcpybuff(af.fil, "/x");
    assertf(strcmp(hts_host_alias_fold(opt, &af), "https://a.com") == 0);
    assertf(strcmp(af.adr, "https://a.com") == 0); /* rewritten in place */
    assertf(strcmp(af.fil, "/x") == 0);            /* the path is not touched */
    /* idempotent: the delayed-type path names the same link again */
    assertf(strcmp(hts_host_alias_fold(opt, &af), "https://a.com") == 0);
    strcpybuff(af.adr, "other.com");
    assertf(strcmp(hts_host_alias_fold(opt, &af), "other.com") == 0);
  }

  /* The dedup key itself: aliases collapse whatever the url hacks say, so
     --host-alias never silently no-ops under -%u0. */
  opt->urlhack = HTS_TRUE;
  opt->no_www_dedup = opt->no_slash_dedup = opt->no_query_dedup = HTS_FALSE;
  assertf(hash_url_equals(opt, "b.com", "/x", "a.com", "/x"));
  assertf(hash_url_equals(opt, "b.com", "/x", "d.com", "/x"));
  assertf(hash_url_equals(opt, "www.b.com", "/x", "a.com", "/x"));
  assertf(!hash_url_equals(opt, "b.com", "/x", "a.com", "/y"));
  assertf(!hash_url_equals(opt, "other.com", "/x", "a.com", "/x"));
  /* with the url hacks off the alias still fires, but it stops covering the
     www. forms: -%u0 asked for those to stay distinct */
  opt->urlhack = HTS_FALSE;
  assertf(hash_url_equals(opt, "b.com", "/x", "a.com", "/x"));
  assertf(!hash_url_equals(opt, "www.b.com", "/x", "a.com", "/x"));
  assertf(!hash_url_equals(opt, "other.com", "/x", "a.com", "/x"));
  opt->urlhack = HTS_TRUE;
  opt->no_www_dedup = HTS_TRUE;
  assertf(hash_url_equals(opt, "b.com", "/x", "a.com", "/x"));
  assertf(!hash_url_equals(opt, "www.b.com", "/x", "a.com", "/x"));
  opt->no_www_dedup = HTS_FALSE;
  StringCopy(opt->host_alias, "");

  printf("host-alias self-test OK\n");
  return 0;
}

/* The dedup key and compare before the no-rules fast paths, frozen. */
static const char *legacy_hash_url_key(hash_struct *hash, const char *adr,
                                       const char *fil, hts_buf dst) {
  char BIGSTK aliasbuf[HTS_URLMAXSIZE * 2];
  const char *const alias =
      hts_host_alias(hash->host_alias, adr, hash->norm_host, HTS_BUF(aliasbuf));
  const char *const adr_canon = alias != NULL ? alias : adr;
  const char *const adr_norm = hash->norm_host
                                   ? jump_normalized_const(adr_canon)
                                   : jump_identification_const(adr_canon);

  assertf(adr_norm != NULL);
  (void) hts_buf_cpy_clip(dst, adr_norm);
  assertf(fil != NULL);
  {
    char BIGSTK keybuf[HTS_URLMAXSIZE];
    const char *const keys = hts_query_strip_keys(hash->strip_query, adr_canon,
                                                  fil, HTS_BUF(keybuf));
    const size_t used = strlen(dst.p);
    char *const tail = &dst.p[used];
    const size_t avail = dst.size - used;

    if ((hash->norm_slash || hash->norm_query || keys != NULL) &&
        strlen(fil) < avail && strlen(fil) < HTS_URLMAXSIZE * 2) {
      fil_normalized_filtered_ex(fil, tail, keys, hash->norm_slash,
                                 hash->norm_query);
    } else {
      (void) strclipbuff(tail, avail, fil);
    }
  }
  return dst.p;
}

static int legacy_key_adrfil_equals(hash_struct *hash, const char *a_adr,
                                    const char *a_fil, const char *b_adr,
                                    const char *b_fil) {
  char BIGSTK a_aliasbuf[HTS_URLMAXSIZE * 2], b_aliasbuf[HTS_URLMAXSIZE * 2];
  const char *a_canon, *b_canon;
  const char *ja;
  const char *jb;

  a_canon = hts_host_alias(hash->host_alias, a_adr, hash->norm_host,
                           HTS_BUF(a_aliasbuf));
  b_canon = hts_host_alias(hash->host_alias, b_adr, hash->norm_host,
                           HTS_BUF(b_aliasbuf));
  if (a_canon == NULL)
    a_canon = a_adr;
  if (b_canon == NULL)
    b_canon = b_adr;
  ja = hash->norm_host ? jump_normalized_const(a_canon)
                       : jump_identification_const(a_canon);
  jb = hash->norm_host ? jump_normalized_const(b_canon)
                       : jump_identification_const(b_canon);
  if (hts_strcasecmp(ja, jb) != 0) {
    return 0;
  }
  {
    char BIGSTK ka[HTS_URLMAXSIZE], kb[HTS_URLMAXSIZE];
    const char *const keysa =
        hts_query_strip_keys(hash->strip_query, a_canon, a_fil, HTS_BUF(ka));
    const char *const keysb =
        hts_query_strip_keys(hash->strip_query, b_canon, b_fil, HTS_BUF(kb));

    if (hash->norm_slash || hash->norm_query || keysa != NULL ||
        keysb != NULL) {
      fil_normalized_filtered_ex(a_fil, hash->normfil, keysa, hash->norm_slash,
                                 hash->norm_query);
      fil_normalized_filtered_ex(b_fil, hash->normfil2, keysb, hash->norm_slash,
                                 hash->norm_query);
      return strcmp(hash->normfil, hash->normfil2) == 0;
    } else {
      return strcmp(a_fil, b_fil) == 0;
    }
  }
}

/* Stand-ins in the corpus for the long host, path and query path. */
static const char hashdiff_long[] = "(long)";
static const char hashdiff_longq[] = "(long query)";

/* The URL corpus, its key buffers and the running counts. */
typedef struct hashdiff_run {
  const char **adr, **fil;
  size_t n, nf;
  char *ko, *kn;
  unsigned long setups, cases, failures, equal, rewritten;
} hashdiff_run;

/* Check every key, and a sample of pairs, of RUN under one HASH setup. */
static void hashdiff_setup(hashdiff_run *run, hash_struct *hash,
                           const char *label) {
  static const size_t sizes[] = {1, 8, 40, HTS_URLMAXSIZE * 4};
  const size_t nf = run->nf;
  size_t i, j, k;

  for (i = 0; i < run->n; i++) {
    for (k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
      memset(run->ko, '#', HTS_URLMAXSIZE * 4);
      memset(run->kn, '#', HTS_URLMAXSIZE * 4);
      legacy_hash_url_key(hash, run->adr[i], run->fil[i],
                          hts_buf_at(run->ko, sizes[k]));
      hash_url_key(hash, run->adr[i], run->fil[i],
                   hts_buf_at(run->kn, sizes[k]));
      run->cases++;
      if (memcmp(run->ko, run->kn, HTS_URLMAXSIZE * 4) != 0) {
        run->failures++;
        printf("hashdiff: key differs: %s size=%u %.40s %.40s\n", label,
               (unsigned) sizes[k], run->adr[i], run->fil[i]);
      }
    }
  }
  /* half the pairs sharing a host or a path, plus a sample of the rest */
  for (i = 0; i < run->n; i++) {
    for (j = 0; j < run->n; j++) {
      const char *const a = run->adr[i], *const af = run->fil[i];
      const char *const b = run->adr[j], *const bf = run->fil[j];
      int eo, en;

      if (i / nf != j / nf && i % nf != j % nf ? (i + j) % 23 != 0
                                               : (i + j + run->setups) % 2 != 0)
        continue;
      eo = legacy_key_adrfil_equals(hash, a, af, b, bf);
      en = hash_url_equals_in(hash, a, af, b, bf);
      run->cases++;
      if (eo != 0) {
        run->equal++;
        /* equal only once normalized: the compare's slow path */
        if (strcmp(a, b) != 0 || strcmp(af, bf) != 0)
          run->rewritten++;
      }
      if ((eo != 0) != (en != 0)) {
        run->failures++;
        printf("hashdiff: equals differs: %s %.40s%.40s vs %.40s%.40s: "
               "old %d new %d\n",
               label, a, af, b, bf, eo, en);
      }
    }
  }
  run->setups++;
}

/* The dedup key and compare agree with their frozen copies on a generated URL
   set, under every urlhack sub-flag and rule set. */
static int st_hashdiff(httrackp *opt, int argc, char **argv) {
  static const char *const rules_strip[] = {"", "sid", "a.com/*=sid\n*=utm",
                                            "*.com/x*=a,sid"};
  static const char *const rules_alias[] = {"", "*.b.com,b.com=https://a.com",
                                            "c.com=www.a.com\nd.com=c.com"};
  static const char *const hosts[] = {"a.com",        "A.COM",
                                      "www.a.com",    "WWW.a.com",
                                      "http://a.com", "https://www.a.com",
                                      "u:p@a.com",    "b.com",
                                      "www.b.com",    "x.b.com",
                                      "c.com",        "d.com",
                                      "a.com:8080",   "",
                                      "primary",      hashdiff_long};
  static const char *const fils[] = {
      "/",           "/x",           "//x",    "/x//y",        "/x?b=1&a=2",
      "/x?a=2&b=1",  "/x?sid=1&a=2", "/x?a=2", "/x?a=2&sid=9", "/x?utm=1",
      "/x?",         "/x?&&",        "x",      "/X",           "/x//y?b&a",
      hashdiff_long, hashdiff_longq};

  enum {
    nh = sizeof(hosts) / sizeof(hosts[0]),
    nf = sizeof(fils) / sizeof(fils[0])
  };

  char *longhost = malloct(HTS_URLMAXSIZE * 2);
  char *longfil = malloct(HTS_URLMAXSIZE * 2);
  char *longqfil = malloct(HTS_URLMAXSIZE * 2);
  const char *adr[nh * nf], *fil[nh * nf];
  hashdiff_run run;
  size_t rs, ra, i, j;
  int flags;

  memset(&run, 0, sizeof(run));
  run.adr = adr;
  run.fil = fil;
  run.n = nh * nf;
  run.nf = nf;
  run.ko = malloct(HTS_URLMAXSIZE * 4);
  run.kn = malloct(HTS_URLMAXSIZE * 4);
  assertf(longhost != NULL && longfil != NULL && longqfil != NULL &&
          run.ko != NULL && run.kn != NULL);
  /* one byte short of the fields the engine stores them in */
  memset(longhost, 'h', HTS_URLMAXSIZE * 2 - 1);
  longhost[HTS_URLMAXSIZE * 2 - 1] = '\0';
  memset(longfil, 'f', HTS_URLMAXSIZE * 2 - 1);
  longfil[0] = '/';
  longfil[HTS_URLMAXSIZE * 2 - 1] = '\0';
  strlcpybuff(longqfil, longfil, HTS_URLMAXSIZE * 2);
  memcpy(longqfil + HTS_URLMAXSIZE * 2 - 16, "?sid=1&b=2&a=3", 14);
  for (i = 0; i < nh; i++) {
    for (j = 0; j < nf; j++) {
      adr[i * nf + j] = hosts[i] == hashdiff_long ? longhost : hosts[i];
      fil[i * nf + j] = fils[j] == hashdiff_long    ? longfil
                        : fils[j] == hashdiff_longq ? longqfil
                                                    : fils[j];
    }
  }

  opt->urlhack = HTS_TRUE;
  for (rs = 0; rs < sizeof(rules_strip) / sizeof(rules_strip[0]); rs++) {
    for (ra = 0; ra < sizeof(rules_alias) / sizeof(rules_alias[0]); ra++) {
      StringCopy(opt->strip_query, rules_strip[rs]);
      StringCopy(opt->host_alias, rules_alias[ra]);
      for (flags = 0; flags < 8; flags++) {
        hash_struct hash;
        char label[64];

        opt->no_www_dedup = (flags & 1) != 0 ? HTS_TRUE : HTS_FALSE;
        opt->no_slash_dedup = (flags & 2) != 0 ? HTS_TRUE : HTS_FALSE;
        opt->no_query_dedup = (flags & 4) != 0 ? HTS_TRUE : HTS_FALSE;
        snprintf(label, sizeof(label), "strip=%u alias=%u flags=%d",
                 (unsigned) rs, (unsigned) ra, flags);
        hash_init(opt, &hash, HTS_TRUE);
        hashdiff_setup(&run, &hash, label);
        hash_free(&hash);
      }
    }
  }
  StringCopy(opt->strip_query, "");
  StringCopy(opt->host_alias, "");
  freet(longhost);
  freet(longfil);
  freet(longqfil);
  freet(run.ko);
  freet(run.kn);
  printf(
      "hashdiff: %lu cases, %lu failures, %lu equal, %lu of them rewritten\n",
      run.cases, run.failures, run.equal, run.rewritten);
  if (run.failures != 0)
    return 1;
  printf("hashdiff: OK\n");
  return 0;
}

/* Build the key for ADR/FIL into ARENA, whose last GUARD bytes are poisoned,
   and report whether those are still untouched. */
static hts_boolean st_hashkey(httrackp *opt, const char *adr, const char *fil,
                              hts_buf arena, size_t guard) {
  hash_struct hash;
  size_t i;

  assertf(guard < arena.size);
  /* poisoned with '#', not 0, or the stray NUL of an off-by-one would read as
     untouched */
  memset(arena.p, '#', arena.size);
  hash_init(opt, &hash, opt->urlhack);
  hash_url_key(&hash, adr, fil, hts_buf_at(arena.p, arena.size - guard));
  hash_free(&hash);
  for (i = arena.size - guard; i < arena.size; i++) {
    if (arena.p[i] != '#')
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Two maximal halves fit the dedup key, and either alone must clip (#1160). */
static int st_hashkey_bounds(httrackp *opt, int argc, char **argv) {
  /* what lien_adrfil.adr / .fil hold, and what a whole key needs */
  enum { field = HTS_URLMAXSIZE * 2, keysize = 2 * field, guard = 64 };

  char *adr = malloct(2 * keysize);
  char *fil = malloct(2 * keysize);
  char *cat = malloct(4 * keysize);
  char *arena = malloct(keysize + guard);
  const hts_buf arena_buf = hts_buf_at(arena, keysize + guard);
  int hack;

  assertf(adr != NULL && fil != NULL && cat != NULL && arena != NULL);
  /* one byte past the save-name key must abort, not write past its array */
  for (hack = 0; hack < argc; hack++) {
    if (strcmp(argv[hack], "overlong") == 0) {
      hash_struct hash;

      memset(adr, 'a', field + 1);
      adr[field + 1] = '\0';
      hash_init(opt, &hash, opt->urlhack);
      (void) hash_savename_next(&hash, 'k', adr);
      printf("hashkey-bounds: overlong save name was accepted\n");
      freet(adr);
      freet(fil);
      freet(cat);
      freet(arena);
      return 1;
    }
  }
  opt->no_www_dedup = opt->no_slash_dedup = opt->no_query_dedup = HTS_FALSE;
  /* the crawler's own key buffer, or every maximal URL would collide */
  assertf(sizeof(((hash_struct *) NULL)->normfil) >= (size_t) keysize);

  /* a host and a path one byte short of their own buffers: nothing here
     normalizes away, so the key is the plain concatenation */
  memset(adr, 'a', field - 1);
  adr[field - 1] = '\0';
  fil[0] = '/';
  memset(fil + 1, 'b', field - 2);
  fil[field - 1] = '\0';
  snprintf(cat, 4 * keysize, "%s%s", adr, fil);
  for (hack = 0; hack < 2; hack++) {
    opt->urlhack = hack != 0 ? HTS_TRUE : HTS_FALSE;
    assertf(st_hashkey(opt, adr, fil, arena_buf, guard));
    assertf(strcmp(arena, cat) == 0);
  }

  /* each half alone past the whole key must be bounded on its own */
  for (hack = 0; hack < 4; hack++) {
    const hts_boolean longadr = (hack & 1) != 0 ? HTS_TRUE : HTS_FALSE;

    memset(adr, 'a', longadr ? keysize + 32 : 8);
    adr[longadr ? keysize + 32 : 8] = '\0';
    fil[0] = '/';
    memset(fil + 1, 'b', longadr ? 8 : keysize + 32);
    fil[(longadr ? 8 : keysize + 32) + 1] = '\0';
    snprintf(cat, 4 * keysize, "%s%s", adr, fil);
    opt->urlhack = (hack & 2) != 0 ? HTS_TRUE : HTS_FALSE;
    assertf(st_hashkey(opt, adr, fil, arena_buf, guard));
    /* clipped and terminated, and a prefix of the pair rather than garbage */
    assertf(strlen(arena) == keysize - 1);
    assertf(strncmp(arena, cat, strlen(arena)) == 0);
  }

  /* --strip-query must not abort on a maximal pair. No rule matches past
     STRJOKER_MAXLEN, so the string must not be clipped to match. */
  {
    const char *const rules = "*=other\n*bbz=sid";
    char keys[64];
    const char *k;

    /* control: the rules do match a short URL */
    k = hts_query_strip_keys(rules, "h.com", "/bbz", HTS_BUF(keys));
    assertf(k != NULL && strcmp(k, "sid") == 0);
    memset(adr, 'a', field - 1);
    adr[field - 1] = '\0';
    fil[0] = '/';
    memset(fil + 1, 'b', field - 3);
    fil[field - 2] = 'z';
    fil[field - 1] = '\0';
    assertf(hts_query_strip_keys(rules, adr, fil, HTS_BUF(keys)) == NULL);
    opt->urlhack = HTS_TRUE; /* and the key builder survives the same pair */
    StringCopy(opt->strip_query, rules);
    assertf(st_hashkey(opt, adr, fil, arena_buf, guard));

    /* the key builder must clip a query past the normalizer's scratch */
    snprintf(fil, 2 * keysize, "/bbz?");
    memset(&fil[5], 'q', field + 64); /* past the normalizer, inside the key */
    fil[5 + field + 64] = '\0';
    assertf(st_hashkey(opt, "h.com", fil, arena_buf, guard));
    StringCopy(opt->strip_query, "");
  }

  /* a maximal save name is keyed by kind and lowercased name */
  {
    hash_struct hash;

    memset(adr, 'A', field);
    adr[field] = '\0';
    hash_init(opt, &hash, opt->urlhack);
    hash_savename_next_set(&hash, 'K', adr, 7);
    hts_lowcase(adr);
    assertf(hash_savename_next(&hash, 'k', adr) == 7);
    assertf(hash_savename_next(&hash, 'j', adr) == 0);
    adr[field - 1] = '\0';
    assertf(hash_savename_next(&hash, 'k', adr) == 0);
    hash_free(&hash);
  }

  freet(adr);
  freet(fil);
  freet(cat);
  freet(arena);
  printf("hashkey-bounds self-test OK\n");
  return 0;
}

/* Under --clean-urls, is (cur, cur_sav) -> moved a same-file redirect? A prior
   row "!fil sav" records a link first. */
static int st_redirect_samefile_clean(httrackp *opt) {
  static const struct {
    const char *cur, *cur_sav, *moved;
    int clean, same;
  } rows[] = {
      /* the trailing-slash pair is one file only under the option */
      {"/about", "", "/about/", 1, 1},
      {"/about/", "foo.com/about/index.html", "/about", 1, 1},
      {"/about", "", "/about/", 0, 0},
      {"/about/", "foo.com/about/index.html", "/about", 0, 0},
      /* a placeholder is no name, so the source's page name stands in */
      {"/about", "foo.com/about.3.delayed", "/about/", 1, 1},
      {"/a", "", "/b", 1, 0},
      {"/A", "", "/a", 1, 0},
      {"/a", "", "/a?page=2", 1, 0},
      {"/a", "", "/a.html", 1, 0},
      {"/a/b", "", "/a/b/", 1, 1},
      /* /a holds a/index.html, and /a/ is not named yet */
      {"!/a", "foo.com/a/index.html", NULL, 1, 0},
      {"/a", "foo.com/a/index.html", "/a/", 1, 1},
      /* then /a/ takes the collision name, because the two are distinct */
      {"!/a/", "foo.com/a/index-2.html", NULL, 1, 0},
      {"/a/", "foo.com/a/index-2.html", "/a", 1, 0},
      {"/a", "foo.com/a/index.html", "/a/", 1, 0},
  };

  cache_back cache;
  struct_back *sback;
  hash_struct hash;
  size_t i;
  int rc = 0;

  StringCopy(opt->path_html_utf8, "");
  memset(&cache, 0, sizeof(cache));
  cache.hashtable = coucal_new(0);
  st_mirror_wiring(opt, &sback, &hash, HTS_FALSE);
  for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
    hts_boolean same;

    opt->clean_urls = rows[i].clean ? HTS_TRUE : HTS_FALSE;
    if (rows[i].cur[0] == '!') {
      assertf(hts_record_link(opt, "foo.com", rows[i].cur + 1, rows[i].cur_sav,
                              "", "", NULL));
      continue;
    }
    same = hts_redirect_same_file(opt, &hash, "foo.com", rows[i].cur,
                                  rows[i].cur_sav, "foo.com", rows[i].moved);
    if (same != (rows[i].same ? HTS_TRUE : HTS_FALSE)) {
      fprintf(stderr, "redirect-samefile: clean=%d %s (%s) -> %s: %s\n",
              rows[i].clean, rows[i].cur, rows[i].cur_sav, rows[i].moved,
              same ? "same file" : "two files");
      rc = 1;
    }
  }
  opt->clean_urls = HTS_FALSE;
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  if (rc == 0)
    printf("redirect-samefile clean self-test OK\n");
  return rc;
}

/* hts_redirect_same_file without --clean-urls, which reads no link table. */
static hts_boolean same_url(httrackp *opt, const char *adr, const char *fil,
                            const char *moved_adr, const char *moved_fil) {
  return hts_redirect_same_file(opt, NULL, adr, fil, "", moved_adr, moved_fil);
}

/* #159: is a redirect a same-file alias? */
static int st_redirect_samefile(httrackp *opt, int argc, char **argv) {
  if (argc >= 1 && strcmp(argv[0], "clean=1") == 0)
    return st_redirect_samefile_clean(opt);
  /* scheme and userinfo collapse (the #159 case); a different path does not */
  assertf(same_url(opt, "http://foo.com", "/a/b", "https://foo.com", "/a/b"));
  assertf(same_url(opt, "http://user@foo.com", "/a", "http://foo.com", "/a"));
  assertf(!same_url(opt, "http://foo.com", "/a", "http://foo.com", "/b"));
  /* www stays distinct here because the crawl's dedup layer folds it */
  opt->urlhack = HTS_TRUE;
  opt->no_www_dedup = opt->no_slash_dedup = opt->no_query_dedup = HTS_FALSE;
  assertf(!same_url(opt, "http://www.foo.com", "/a", "http://foo.com", "/a"));
  /* slash/query fold only when the dedup flag is on */
  assertf(same_url(opt, "https://foo.com", "/a//b", "http://foo.com", "/a/b"));
  assertf(same_url(opt, "https://foo.com", "/p?b=2&a=1", "http://foo.com",
                   "/p?a=1&b=2"));
  opt->no_slash_dedup = opt->no_query_dedup = HTS_TRUE;
  assertf(!same_url(opt, "https://foo.com", "/a//b", "http://foo.com", "/a/b"));
  assertf(!same_url(opt, "https://foo.com", "/p?b=2&a=1", "http://foo.com",
                    "/p?a=1&b=2"));
  /* but a pure scheme alias still collapses regardless of dedup opt-outs */
  assertf(same_url(opt, "http://foo.com", "/a/b", "https://foo.com", "/a/b"));
  opt->no_slash_dedup = opt->no_query_dedup = HTS_FALSE;
  printf("redirect-samefile self-test OK\n");
  return 0;
}

/* Builds an n-byte path ending in '/', so bauth_prefix() keeps all of it. */
static void st_urlbounds_path(hts_buf fil, size_t n) {
  assertf(n >= 2 && n < fil.size);
  memset(fil.p, 'a', n);
  fil.p[0] = fil.p[n - 1] = '/';
  fil.p[n] = '\0';
}

/* Each consumer of an HTS_URLMAXSIZE*2 buffer must refuse an oversized fil
   itself (#1561). The cases sit on that boundary. */
static int st_urlbounds(httrackp *opt, int argc, char **argv) {
  const htsfilters savedfilters = opt->filters;
  const hts_wizard savedwizard = opt->wizard;
  const int savedgetmode = opt->getmode;
  const hts_robots savedrobots = opt->robots;
  lien_url **savedliens = opt->liens;
  FILE *savedlog = opt->log;
  /* lien_url holds non-const strings, so the primary link owns its own */
  char adrbuf[] = "www.example.com", filroot[] = "/", savname[] = "index.html";
  const char *const adr = adrbuf;
  /* the wizard builds "http://" + adr + fil, basic auth builds "http://" + adr
   * + fil */
  const size_t wzfits =
      HTS_URLMAXSIZE * 2 - strlen("http://") - strlen(adr) - 1;
  const size_t bafits =
      HTS_URLMAXSIZE * 2 - strlen("http://") - strlen(adr) - 1;
  char BIGSTK fil[HTS_URLMAXSIZE * 2];
  char BIGSTK prefix[HTS_URLMAXSIZE * 2];
  lien_url primary, *liens[1];
  t_cookie *cookie = calloct(sizeof(t_cookie), 1);
  char **filters = NULL;
  int filptr = 0, prio = 0;

  assertf(cookie != NULL);
  opt->log = NULL; /* the paths below are 2 KB of noise */
  assertf(filters_init(&filters, opt->maxfilter, 0) != 0);
  opt->filters.filters = &filters;
  opt->filters.filptr = &filptr;

  /* hts_testlinksize(): -1 is "forbidden" to hts_size_rules_refuse() */
  st_urlbounds_path(HTS_BUF(fil), wzfits);
  assertf(hts_testlinksize(opt, adr, fil, 1) == 0);
  st_urlbounds_path(HTS_BUF(fil), wzfits + 1);
  assertf(hts_testlinksize(opt, adr, fil, 1) == -1);

  /* This goes first, because bauth_check() skips the key on an empty jar and
     the refused lookups below must read it. */
  strcpybuff(fil, "/secure/page.html?a=b");
  assertf(bauth_prefix(prefix, sizeof(prefix), adr, fil) == prefix);
  assertf(strcmp(prefix, "http://www.example.com/secure/") == 0);
  assertf(bauth_add(cookie, adr, fil, "dXNlcjpwYXNz") == 1);
  assertf(bauth_check(cookie, adr, fil) != NULL);
  /* a prefix already stored is no failure */
  assertf(bauth_add(cookie, adr, fil, "dXNlcjpwYXNz") == 1);

  /* A login learned on https is not offered to plain http, and vice versa. */
  assertf(bauth_add(cookie, "https://www.example.com", "/s/p.html",
                    "aHR0cHM=") == 1);
  assertf(bauth_check(cookie, "https://www.example.com", "/s/q.html") != NULL);
  assertf(bauth_check(cookie, "http://www.example.com", "/s/q.html") == NULL);
  assertf(bauth_check(cookie, "www.example.com", "/s/q.html") == NULL);
  /* a host that reads as "https:" must not reach the https entry */
  assertf(bauth_check(cookie, "http://https:", "//www.example.com/s/q.html") ==
          NULL);
  /* a proxied ftp:// URL never gets the web login, nor the reverse */
  assertf(bauth_prefix(prefix, sizeof(prefix), "ftp://www.example.com",
                       "/secure/x.bin") == prefix);
  assertf(strcmp(prefix, "ftp://www.example.com/secure/") == 0);
  assertf(bauth_check(cookie, "ftp://www.example.com", "/secure/x.bin") ==
          NULL);
  assertf(bauth_check(cookie, "FTP://www.example.com", "/secure/") == NULL);
  assertf(bauth_check(cookie, "ftp://www.example.com", "/s/q.html") == NULL);
  assertf(bauth_add(cookie, "ftp://ftp.example.com", "/f/p.bin", "ZnRw") == 1);
  assertf(bauth_check(cookie, "ftp://ftp.example.com", "/f/q.bin") != NULL);
  assertf(bauth_check(cookie, "ftp.example.com", "/f/q.bin") == NULL);
  assertf(bauth_check(cookie, "https://ftp.example.com", "/f/q.bin") == NULL);
  /* an http login follows a redirect to https, and a later https login is
     still stored beside it */
  assertf(bauth_add(cookie, "old.example.com", "/d/p.html", "aHR0cA==") == 1);
  assertf(bauth_check(cookie, "https://old.example.com", "/d/q.html") != NULL);
  assertf(bauth_add(cookie, "https://old.example.com", "/d/p.html",
                    "aHR0cHM=") == 1);
  assertf(strcmp(bauth_check(cookie, "https://old.example.com", "/d/q.html"),
                 "aHR0cHM=") == 0);
  assertf(strcmp(bauth_check(cookie, "old.example.com", "/d/q.html"),
                 "aHR0cA==") == 0);
  assertf(bauth_check(cookie, "https://other.example.com", "/s/q.html") ==
          NULL);

  /* bauth_site_login(): the one login stored for a scheme and host */
  assertf(st_is(bauth_site_login(cookie, adr), "dXNlcjpwYXNz"));
  assertf(st_is(bauth_site_login(cookie, "user:pass@www.example.com"),
                "dXNlcjpwYXNz"));
  assertf(
      st_is(bauth_site_login(cookie, "https://www.example.com"), "aHR0cHM="));
  assertf(bauth_site_login(cookie, "www.example.co") == NULL);
  assertf(bauth_site_login(cookie, "www.example.com:81") == NULL);
  assertf(bauth_site_login(cookie, "other.example.com") == NULL);
  assertf(bauth_site_login(NULL, adr) == NULL);
  assertf(bauth_add(cookie, "one.example.com", "/a/", "QQ==") == 1);
  assertf(bauth_add(cookie, "one.example.com", "/c/", "QQ==") == 1);
  assertf(st_is(bauth_site_login(cookie, "one.example.com"), "QQ=="));
  /* two different logins on one site: neither is offered */
  assertf(bauth_add(cookie, "one.example.com", "/b/", "Qg==") == 1);
  assertf(bauth_site_login(cookie, "one.example.com") == NULL);
  /* even typed for one folder, where the first still answers */
  assertf(bauth_add(cookie, "two.example.com", "/x/", "QQ==") == 1);
  assertf(bauth_add(cookie, "two.example.com", "/x/p2", "Qg==") == 1);
  assertf(bauth_site_login(cookie, "two.example.com") == NULL);
  assertf(st_is(bauth_check(cookie, "two.example.com", "/x/p2"), "QQ=="));

  /* hts_login_for_401(): only a 401 to a request that went out bare */
  {
    t_cookie *const kept = opt->cookie;
    htsblk r401, r403, rsent;

    hts_init_htsblk(&r401);
    r401.statuscode = 401;
    r401.sent_bare = 1;
    r403 = r401;
    r403.statuscode = 403;
    rsent = r401;
    rsent.sent_bare = 0;
    assertf(bauth_add(cookie, "three.example.com", "/a/", "QQ==") == 1);
    opt->cookie = cookie;
    assertf(st_is(hts_login_for_401(opt, &r401, "three.example.com", "/b/x"),
                  "QQ=="));
    assertf(hts_login_for_401(opt, &r403, "three.example.com", "/b/x") == NULL);
    assertf(hts_login_for_401(opt, &rsent, "three.example.com", "/b/x") ==
            NULL);
    assertf(hts_login_for_401(opt, &r401, "u:p@three.example.com", "/b/x") ==
            NULL);
    assertf(hts_login_for_401(opt, &r401, "three.example.com", "/robots.txt") ==
            NULL);
    assertf(hts_login_for_401(opt, &r401, "two.example.com", "/b/x") == NULL);
    assertf(hts_file_login_for_401(opt, &r401, "three.example.com", "/b/x"));
    assertf(st_is(bauth_check(cookie, "three.example.com", "/b/y"), "QQ=="));
    /* a sibling sent bare before the folder was filed still gets its retry */
    assertf(hts_file_login_for_401(opt, &r401, "three.example.com", "/b/y"));
    assertf(!hts_file_login_for_401(opt, &rsent, "three.example.com", "/b/y"));
    opt->cookie = NULL;
    assertf(hts_login_for_401(opt, &r401, "three.example.com", "/c/x") == NULL);
    opt->cookie = kept;
  }

  /* bauth_prefix(): the key it keeps fills its buffer to the last byte, and
     #1561's guard then refuses to store a key wider than bauth_chain */
  st_urlbounds_path(HTS_BUF(fil), bafits);
  assertf(bauth_prefix(prefix, sizeof(prefix), adr, fil) == prefix);
  assertf(strlen(prefix) == HTS_URLMAXSIZE * 2 - 1);
  assertf(bauth_add(cookie, adr, fil, "dXNlcjpwYXNz") == 0);
  /* one byte more: no key at all, and both callers survive the NULL */
  st_urlbounds_path(HTS_BUF(fil), bafits + 1);
  assertf(bauth_prefix(prefix, sizeof(prefix), adr, fil) == NULL);
  assertf(bauth_check(cookie, adr, fil) == NULL);
  assertf(bauth_add(cookie, adr, fil, "dXNlcjpwYXNz") == 0);

  /* hts_acceptlink_()'s wizard arm builds the same pair. A primary link (ptr
     0) resolves without asking the front end, so the verdict is the guard's:
     0 authorized, 1 forbidden. */
  memset(&primary, 0, sizeof(primary));
  primary.adr = adrbuf;
  primary.fil = filroot;
  primary.sav = savname;
  liens[0] = &primary;
  opt->liens = liens;
  opt->wizard = HTS_WIZARD_ASK;
  opt->getmode |= HTS_GETMODE_NONHTML;
  opt->robots = HTS_ROBOTS_NEVER;
  st_urlbounds_path(HTS_BUF(fil), wzfits);
  assertf(hts_acceptlink(opt, 0, adr, fil, NULL, NULL, HTS_FALSE, &prio,
                         NULL) == 0);
  filptr = 0; /* the primary link left its own filters */
  st_urlbounds_path(HTS_BUF(fil), wzfits + 1);
  assertf(hts_acceptlink(opt, 0, adr, fil, NULL, NULL, HTS_FALSE, &prio,
                         NULL) == 1);

  /* This fails once ident_url_absolute() stops yielding an oversized path. */
  {
    lien_adrfil af;
    char BIGSTK url[HTS_URLMAXSIZE * 2];

    memset(url, 'a', sizeof(url) - 1);
    memcpy(url, "h.test/", 7);
    url[sizeof(url) - 1] = '\0';
    assertf(ident_url_absolute(url, &af) >= 0);
    assertf(strcmp(af.adr, "h.test") == 0);
    assertf(hts_testlinksize(opt, af.adr, af.fil, 1) == -1);
  }

  opt->log = savedlog;
  opt->liens = savedliens;
  opt->wizard = savedwizard;
  opt->getmode = savedgetmode;
  opt->robots = savedrobots;
  bauth_free(cookie);
  freet(cookie);
  freet(filters[0]);
  freet(filters);
  opt->filters = savedfilters;
  printf("urlbounds self-test OK (wizard %d/%d, auth %d/%d)\n", (int) wzfits,
         (int) wzfits + 1, (int) bafits, (int) bafits + 1);
  return 0;
}

/* ------------------------------------------------------------ */
/* Registry: this module's tests, in the order -#test lists them. */
/* ------------------------------------------------------------ */

enum { RS_ROOM = 64, RS_GUARD = 8 };

/* Does escaping in, in a size-byte buffer poisoned past its end, give want? */
static hts_boolean rs_check(const char *in, size_t size, const char *want,
                            hts_boolean host_first) {
  char buf[RS_ROOM + RS_GUARD];
  size_t i;
  hts_boolean ok;

  memset(buf, '#', sizeof(buf));
  strlcpybuff(buf, in, sizeof(buf));
  url_savename_escape_reserved(hts_buf_at(buf, size), host_first);
  ok = strcmp(buf, want) == 0 ? HTS_TRUE : HTS_FALSE;
  for (i = size > strlen(in) ? size : strlen(in) + 1; i < sizeof(buf); i++) {
    if (buf[i] != '#')
      ok = HTS_FALSE;
  }
  if (!ok)
    printf("reserved: '%s' size %lu%s gave '%s', want '%s'\n", in,
           (unsigned long) size, host_first ? "" : " no host", buf, want);
  return ok;
}

static int st_reserved(httrackp *opt, int argc, char **argv) {
  /* clang-format off */
  static const char *const names[] = {
    "prn", "con", "aux", "nul",
    "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9",
    "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
    "com0", "lpt0",
    "com\xc2\xb9", "com\xc2\xb2", "com\xc2\xb3",
    "lpt\xc2\xb9", "lpt\xc2\xb2", "lpt\xc2\xb3",
    "conin$", "conout$", "clock$",
    "emmxxxx0", "xmsxxxx0", "setverxx",
    "hts-cache", "hts-tmp", "hts-bundles"
  };
  /* clang-format on */

  /* A size of 0 means room to spare. These names open with the host. */
  static const struct {
    size_t size;
    const char *in, *want;
  } rows[] = {
      {0, "D/CoN", "D/CoN_"},
      {0, "d/x/con", "d/x/con_"},
      {0, "d/con/d", "d/con_/d"},
      {0, "d/con/", "d/con_/"},
      {0, "a//con", "a//con_"},
      {0, "con", "con_"},
      {0, "d/lpt0.txt", "d/lpt0_.txt"},
      {0, "com\xc2\xb2/d", "com\xc2\xb2_/d"},
      {0, "d/com\xc2\xb9\xc2\xb9", "d/com\xc2\xb9\xc2\xb9"},
      {9, "d/com\xc2\xb9.", "d/com_."},
      {0, "con/d", "con_/d"},
      {0, "aux.example.com/d", "aux.example.com/d"},
      {0, "/aux.example.com/d", "/aux.example.com/d"},
      {0, "aux.example.com", "aux_.example.com"},
      {0, "/aux.example.com", "/aux_.example.com"},
      {0, "con.", "con_."},
      {0, "con ", "con_ "},
      {0, "con .x/d", "con_ .x/d"},
      {0, "d/con.txt", "d/con_.txt"},
      {0, "d/com1.tar.gz", "d/com1_.tar.gz"},
      {0, "d/con.", "d/con_."},
      {0, "d/con..", "d/con_.."},
      {0, "d/con ", "d/con_ "},
      {0, "d/con . ", "d/con_ . "},
      {0, "d/con x", "d/con x"},
      {0, "d/con .x", "d/con_ .x"},
      {0, "d/con  .x", "d/con_  .x"},
      {0, "d/cons", "d/cons"},
      {0, "d/com10", "d/com10"},
      {0, "d/xcon", "d/xcon"},
      {0, "d/lpt", "d/lpt"},
      {0, "d/auxx", "d/auxx"},
      {0, "d/conin", "d/conin"},
      {0, "d/conin$", "d/conin$_"},
      {0, "d/hts-cachex", "d/hts-cachex"},
      {0, "hts-log.txt", "hts_-log.txt"},
      {0, "HTS-Log.txt", "HTS_-Log.txt"},
      {0, "d/hts-log.txt", "d/hts-log.txt"},
      {0, "site.hts", "site.hts_"},
      {0, "Site.HTS", "Site.HTS_"},
      {0, "site.hts. ", "site.hts_. "},
      {0, "d/site.hts", "d/site.hts"},
      {0, "site.html", "site.html"},
      {0, "site.htsx", "site.htsx"},
      {0, "graphts", "graphts"},
      {0, "hts-bundles/site.hts", "hts-bundles_/site.hts"},
      /* As a case-folding file system reads them: long s, Kelvin sign and
         dotless i fold to ASCII, ZWNJ, soft hyphen and BOM are dropped. */
      {0, "ht\xc5\xbf-cache/d", "ht\xc5\xbf-cache_/d"},
      {0, "d/HT\xc5\xbf-TMP", "d/HT\xc5\xbf-TMP_"},
      {0, "d/hts-c\342\200\214ache/d", "d/hts-c\342\200\214ache_/d"},
      {0, "d/hts-bundle\xc5\xbf", "d/hts-bundle\xc5\xbf_"},
      {0, "d/hts-tmp\xe2\x80\x8c.x", "d/hts-tmp_\xe2\x80\x8c.x"},
      {0, "\xc2\xadhts-tmp\xef\xbb\xbf. /d",
       "\xc2\xadhts-tmp_\xef\xbb\xbf. /d"},
      {0, "\xc2\xadhts-tmp\xef\xbb\xbf. ", "\xc2\xadhts_-tmp\xef\xbb\xbf. "},
      {0, "d/cloc\xe2\x84\xaa$", "d/cloc\xe2\x84\xaa$_"},
      {0, "d/con\xc4\xb1n$", "d/con\xc4\xb1n$_"},
      {0, "ht\xc5\xbf-log.txt", "ht\xc5\xbf_-log.txt"},
      {0, "site.ht\xc5\xbf", "site.ht\xc5\xbf_"},
      {0, "site.hts\xe2\x80\x8c. ", "site.hts_\xe2\x80\x8c. "},
      {0, "cookie\xc5\xbf.txt", "cookie\xc5\xbf.txt_"},
      {0, "libhttrac\xe2\x84\xaa-plugin.so",
       "libhttrac\xe2\x84\xaa-plugin.so_"},
      {0, "d/ht\xc5\xbf-cachex", "d/ht\xc5\xbf-cachex"},
      {0, "d/hts-tmp\xe2\x80\x8cx", "d/hts-tmp\xe2\x80\x8cx"},
      {0, "d/ht\xc5\xbf\xc5\xbf-cache", "d/ht\xc5\xbf\xc5\xbf-cache"},
      {0, "d/hts-cach\xc3\xa9", "d/hts-cach\xc3\xa9"},
      {0, "d/hts-tmp\xff", "d/hts-tmp\xff"},
      {0, "d/hts-tmp\xe2\x80", "d/hts-tmp\xe2\x80"},
      {0, "d/\xe2\x80\x8c", "d/\xe2\x80\x8c"},
      {0, "d/ht\xc5\xbf-log.txt", "d/ht\xc5\xbf-log.txt"},
      {0, "site.ht\xc5\xbf\xc5\xbf", "site.ht\xc5\xbf\xc5\xbf"},
      {0, "d/con\xc4\xb0n$", "d/con\xc4\xb0n$_"},
      {0,
       "d/hts-\xf3\xa0\x80\x81"
       "cache/d",
       "d/hts-\xf3\xa0\x80\x81"
       "cache_/d"},
      {0, "cookies.txt\xe2\x80\x8c", "cookies.txt_\xe2\x80\x8c"},
      {0, "d\\con", "d\\con"},
      {0, "nul/con.x/aux", "nul_/con_.x/aux_"},
      /* A full buffer overwrites the name's last byte instead. */
      {6, "d/con", "d/co_"},
      {7, "d/con", "d/con_"},
      {4, "con", "co_"},
      {8, "aux/con", "au_/co_"},
      {9, "aux/con", "aux_/co_"},
      {9, "aux/conx", "au_/conx"},
      {9, "nul/con.", "nu_/co_."},
      {10, "d/con.txt", "d/co_.txt"},
      {10, "hts-cache", "ht_-cache"},
      {9, "site.hts", "site.ht_"},
      {12, "d/hts-tmp\xc2\xad", "d/hts-tm_\xc2\xad"},
      {7, "d/lpt1", "d/lpt_"},
      {10, "d/con   x", "d/con   x"},
      {9, "d/con . ", "d/co_ . "},
  };

  /* With no host in front (-N100, --get, a template without %h), the first
     component is the site's own, so a '.' ends a device name there too. */
  static const struct {
    const char *in, *want;
  } nohost[] = {
      {"com1", "com1_"},
      {"COM1.bin", "COM1_.bin"},
      {"nul.txt", "nul_.txt"},
      {"lpt9", "lpt9_"},
      {"conin$.x", "conin$_.x"},
      {"\302\255com1.bin", "\302\255com1_.bin"},
      {"com1\xe2\x80\x8c.bin", "com1_\xe2\x80\x8c.bin"},
      {"con\xc4\xb1n$.txt", "con\xc4\xb1n$_.txt"},
      {"com1.bin/x.bin", "com1_.bin/x.bin"},
      {"/com1.bin", "/com1_.bin"},
      {"aux.example.com/d", "aux_.example.com/d"},
      {"com10.bin", "com10.bin"},
      {"cons.html", "cons.html"},
      {"com0.txt", "com0_.txt"},
      {"lpt\xc2\xb9.x", "lpt\xc2\xb9_.x"},
      {"COM\xc2\xb3", "COM\xc2\xb3_"},
  };

  char in[RS_ROOM], want[RS_ROOM];
  char *last;
  unsigned long cases = 0, failures = 0;
  size_t i;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
    snprintf(in, sizeof(in), "d/%s", names[i]);
    snprintf(want, sizeof(want), "d/%s_", names[i]);
    failures += rs_check(in, RS_ROOM, want, HTS_TRUE) ? 0 : 1;
    /* a full buffer swaps the last character, all its bytes, for '_' */
    strcpybuff(want, in);
    last = hts_lastcharptr(want);
    while (((unsigned char) *last & 0xC0) == 0x80)
      last--;
    last[0] = '_';
    last[1] = '\0';
    failures += rs_check(in, strlen(in) + 1, want, HTS_TRUE) ? 0 : 1;
    cases += 2;
  }
  for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
    failures += rs_check(rows[i].in, rows[i].size != 0 ? rows[i].size : RS_ROOM,
                         rows[i].want, HTS_TRUE)
                    ? 0
                    : 1;
    cases++;
  }
  for (i = 0; i < sizeof(nohost) / sizeof(nohost[0]); i++) {
    failures +=
        rs_check(nohost[i].in, RS_ROOM, nohost[i].want, HTS_FALSE) ? 0 : 1;
    cases++;
  }
  /* The caller may pass size 0, and nothing is written then. */
  failures += rs_check("con", 0, "con", HTS_TRUE) ? 0 : 1;
  cases++;
  printf("reserved: %lu cases, %lu failures\n", cases, failures);
  if (failures != 0)
    return 1;
  printf("reserved: OK\n");
  return 0;
}

/* url_md5() clips its digest, url_savename_refname() refuses a short buffer. */
static int st_name_sized(httrackp *opt, int argc, char **argv) {
  /* MD5 of "a=1" */
  static const char md5[] = "3872c9ae3f427af0be0ead09d07ae2cf";
  /* The caps are 8 bytes, one byte short, and an exact fit. */
  const size_t mcaps[] = {8, sizeof(md5) - 1, sizeof(md5)};
  char want[64];
  size_t k;
  int fail = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  if (!url_savename_refname("www.example.com", "/", HTS_BUF(want)) ||
      strlen(want) != strlen(CACHE_REFNAME "/") + 32 + strlen(".ref")) {
    printf("name-sized: refname is '%s'\n", want);
    return 1;
  }
  for (k = 0; k < 3; k++) {
    const size_t mcap = mcaps[k];
    char *buf = st_sized_alloc(mcap);

    if (url_md5(hts_buf_at(buf, mcap), "/p?a=1") != buf ||
        !st_sized_clip_ok(buf, mcap, md5)) {
      printf("name-sized: url_md5 into %u bytes is '%.*s'\n", (unsigned) mcap,
             (int) mcap, buf);
      fail = 1;
    }
    buf[0] = 'Q';
    if (url_md5(hts_buf_at(buf, mcap), "/p") != buf ||
        !st_sized_clip_ok(buf, mcap, "")) {
      printf("name-sized: url_md5 without a query into %u bytes\n",
             (unsigned) mcap);
      fail = 1;
    }
    freet(buf);
  }
  {
    const size_t len = strlen(want);
    const size_t rcaps[] = {8, len, len + 1};

    for (k = 0; k < 3; k++) {
      const size_t rcap = rcaps[k];
      char *buf = st_sized_alloc(rcap);
      hts_boolean fit, ok;

      buf[0] = 'Q'; /* so a refusal must clear it */
      fit = url_savename_refname("www.example.com", "/", hts_buf_at(buf, rcap));
      if (rcap == len + 1)
        ok = fit && strcmp(buf, want) == 0;
      else
        ok = !fit && buf[0] == '\0';
      if (!ok || !st_sized_guard_ok(buf, rcap)) {
        printf("name-sized: refname into %u bytes is '%.*s'\n", (unsigned) rcap,
               (int) rcap, buf);
        fail = 1;
      }
      freet(buf);
    }
  }
  return st_verdict("name-sized", fail);
}

/* The SNI and Origin writers refuse a short buffer. */
static int st_leaf_sized(httrackp *opt, int argc, char **argv) {
  static const char sni[] = "www.example.com";
  static const char origin[] = "https://www.example.com:8443";
  char *buf;
  size_t k;
  int fail = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  for (k = 0; k < 2; k++) {
    const hts_boolean fit = k == 1 ? HTS_TRUE : HTS_FALSE;
    const size_t scap = sizeof(sni) - 1 + k, ocap = sizeof(origin) - 1 + k;

    buf = st_sized_alloc(scap);
    buf[0] = 'Q'; /* so a refusal must clear it */
    if (hts_sni_hostname("u@www.example.com:8443", hts_buf_at(buf, scap)) !=
            fit ||
        strcmp(buf, fit ? sni : "") != 0 || !st_sized_guard_ok(buf, scap)) {
      printf("leaf-sized: sni into %u bytes\n", (unsigned) scap);
      fail = 1;
    }
    freet(buf);
    buf = st_sized_alloc(ocap);
    if (hts_fetch_origin("https://www.example.com:8443/x",
                         hts_buf_at(buf, ocap)) != fit ||
        (fit && strcmp(buf, origin) != 0) || !st_sized_guard_ok(buf, ocap)) {
      printf("leaf-sized: origin into %u bytes\n", (unsigned) ocap);
      fail = 1;
    }
    freet(buf);
  }
  buf = st_sized_alloc(sizeof(sni));
  buf[0] = 'Q';
  if (hts_sni_hostname("1.2.3.4:80", hts_buf_at(buf, sizeof(sni))) ||
      buf[0] != '\0') {
    printf("leaf-sized: sni of an address\n");
    fail = 1;
  }
  freet(buf);
  return st_verdict("leaf-sized", fail);
}

const struct selftest_entry selftests_name[] = {
    {"leaf-sized", "",
     "the internal sized writers never write past their buffer", st_leaf_sized},
    {"name-sized", "",
     "url_md5() and url_savename_refname() stay inside the buffer they are "
     "given",
     st_name_sized},
    {"urlbounds", "",
     "an over-long path is refused by the wizard and auth consumers",
     st_urlbounds},
    {"simplify", "<path>", "collapse ./ and ../ in a path", st_simplify},
    {"refname", "<adr> <fil>", "cache ref file name of a URL", st_refname},
    {"expandhome", "<path>", "expand a leading ~/ into $HOME", st_expandhome},
    {"stripquery", "", "--strip-query pattern/key stripping self-test",
     st_stripquery},
    {"urlhack", "", "-%u url-hack sub-flag (www/slash/query) self-test",
     st_urlhack},
    {"hostalias", "", "--host-alias hostname folding self-test", st_hostalias},
    {"tlssplit", "", "--check-cert keeps https links apart from http",
     st_tlssplit},
    {"hashkey-bounds", "", "dedup key holds a maximal host+path (#1160)",
     st_hashkey_bounds},
    {"hashdiff", "", "dedup key and compare match their frozen copies",
     st_hashdiff},
    {"redirect-samefile", "[clean=1]",
     "same-file redirect detection self-test (#159)", st_redirect_samefile},
    {"relative", "<link> <curr-file> [ci]", "relative link between two paths",
     st_relative},
    {"resolve", "<link> <adr> <fil> [start]",
     "resolve a link against an origin", st_resolve},
    {"identurl", "<url>", "split an absolute URL into (adr, fil)", st_identurl},
    {"identrel", "", "every relative-URL arm bounds the path it builds",
     st_identrel},
    {"toport", "<url>...", "port separator found in a URL authority",
     st_toport},
    {"identabs", "", "ident_url_absolute one-byte fil[] overflow self-test",
     st_identabs},
    {"stripport", "", "default :80 port strip preserves host (#627)",
     st_stripport},
    {"getext", "",
     "extension finders: the query, directory dots and separators", st_getext},
    {"savename", "<fil> <content-type> [key=value ...]",
     "local save-name for a URL", st_savename},
    {"savename-collide", "",
     "case variants of one name rename without probing every suffix",
     st_savename_collide},
    {"savename-sequence", "",
     "save-names of url_savename() call sequences match a name-by-name walk",
     st_savename_sequence},
    {"savename-addstr", "",
     "save-name append clips to the destination size (#1269)",
     st_savename_addstr},
    {"savename-addtail", "",
     "default name and extension arrive whole on a full buffer (#1269)",
     st_savename_addtail},
    {"reserved", "", "DOS device and engine directory names are escaped",
     st_reserved},
    {NULL, NULL, NULL, NULL},
};
