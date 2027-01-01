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
/* File: htslib_selftest.c subroutines:                         */
/*       self-tests for the engine utility primitives           */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"
#include "htsname.h"
#include "htsfetch.h"
#include "htspsl.h"
#include "htsalias.h"
#include "htsbuf.h"
#include "htsshared.h"

#include <ctype.h>
#include <limits.h>
#include <locale.h>
#include <stdint.h>
#ifndef _WIN32
#include <sys/wait.h> /* the forking sigterm self-test reaps its children */
#endif

/* Prints and counts a failed check at the self-test's line. */
static int mono_fail(int line, hts_boolean ok) {
  if (ok)
    return 0;
  printf("FAIL line %d\n", line);
  return 1;
}

/* -#test=mono: the monotonic clock's units, its never deadline and timeouts. */
static int st_mono(httrackp *opt, int argc, char **argv) {
  const hts_mono t = hts_mono_from_ms(5000);
  const hts_mono now = hts_mono_now();
  int errors = 0;

  errors +=
      mono_fail(__LINE__, hts_mono_diff_ms(hts_mono_add_s(t, 2), t) == 2000);
  errors +=
      mono_fail(__LINE__, hts_mono_diff_ms(hts_mono_add_ms(t, 2), t) == 2);
  errors += mono_fail(__LINE__,
                      hts_mono_diff_ms(hts_mono_add_ms(t, -7000), t) == -7000);
  errors +=
      mono_fail(__LINE__, hts_mono_diff_ms(t, hts_mono_add_s(t, 1)) == -1000);
  /* seconds widen before the multiply, so INT_MAX does not wrap */
  errors += mono_fail(__LINE__, hts_mono_diff_ms(hts_mono_add_s(t, INT_MAX),
                                                 t) == (TStamp) INT_MAX * 1000);
  errors += mono_fail(__LINE__, hts_mono_before(t, hts_mono_add_ms(t, 1)));
  errors += mono_fail(__LINE__, !hts_mono_before(t, t));
  errors += mono_fail(__LINE__, !hts_mono_before(hts_mono_add_ms(t, 1), t));
  errors += mono_fail(__LINE__, hts_mono_before(now, hts_mono_never()));
  errors += mono_fail(__LINE__, hts_mono_before(hts_mono_add_s(now, INT_MAX),
                                                hts_mono_never()));
  errors += mono_fail(__LINE__, !hts_mono_before(hts_mono_never(), now));
  errors += mono_fail(__LINE__, !hts_mono_before(hts_mono_now(), now));
  /* a timeout counts milliseconds, so a crossed second boundary is not one */
  errors +=
      mono_fail(__LINE__, !hts_timeout_elapsed(hts_mono_add_ms(t, 999),
                                               hts_mono_add_ms(t, 1001), 1));
  errors +=
      mono_fail(__LINE__, !hts_timeout_elapsed(t, hts_mono_add_ms(t, 999), 1));
  errors +=
      mono_fail(__LINE__, hts_timeout_elapsed(t, hts_mono_add_ms(t, 1000), 1));
  errors +=
      mono_fail(__LINE__, !hts_timeout_elapsed(t, hts_mono_add_s(t, 29), 30));
  errors +=
      mono_fail(__LINE__, hts_timeout_elapsed(t, hts_mono_add_s(t, 30), 30));
  errors += mono_fail(__LINE__, hts_timeout_elapsed(t, t, 0));
  errors +=
      mono_fail(__LINE__, hts_timeout_elapsed(t, hts_mono_add_ms(t, -1), -1));
  printf("%s\n", errors == 0 ? "ok" : "FAIL");
  return errors == 0 ? 0 : 1;
}

/* Prints the long and the short rendering of a duration. */
static int st_duration(httrackp *opt, int argc, char **argv) {
  char lng[256], shrt[256];

  (void) opt;
  if (argc < 1)
    return 1;
  sec2str(HTS_BUF(lng), (TStamp) strtoll(argv[0], NULL, 10));
  qsec2str_sized(HTS_SIZED(shrt), (TStamp) strtoll(argv[0], NULL, 10));
  printf("%s|%s\n", lng, shrt);
  return 0;
}

/* Base-64 of ARGV[0], repeated ARGV[1] times, with CRLF when ARGV[2] is 1,
   into an output of ARGV[3] bytes. */
static int st_base64(httrackp *opt, int argc, char **argv) {
  char one[256], in[4096], out[8192];
  const size_t n = argc < 1 ? 0 : st_decode_body(argv[0], HTS_BUF(one));
  const int repeat = argc < 2 ? 1 : atoi(argv[1]);
  const size_t size = argc < 4 ? sizeof(out) : (size_t) atoi(argv[3]);
  size_t len = 0, i;
  int r;

  (void) opt;
  if (argc < 1 || repeat < 0 || (size_t) repeat > sizeof(in) / (n + 1) ||
      size > sizeof(out))
    return 1;
  for (r = 0; r < repeat; r++, len += n)
    memcpy(in + len, one, n);
  code64(hts_span_at(in, len), hts_buf_at(out, size),
         argc > 2 && atoi(argv[2]) != 0 ? HTS_TRUE : HTS_FALSE);
  for (i = 0; out[i] != '\0'; i++) {
    if (out[i] == '\r')
      fputs("\\r", stdout);
    else if (out[i] == '\n')
      fputs("\\n", stdout);
    else
      putchar(out[i]);
  }
  putchar('\n');
  return 0;
}

/* very minimalistic internal tests */
static void basic_selftests(void) {
  // BUG 756328
  const char *const source =
      "/intent/"
      "tweet?url=https%3A%2F%2Fwww.httrack.com%2Fvacatures%2F1562519%"
      "2Fmedewerker-data-services&text=Medewerker+Data+Services&via=httrackcom";
  char buffer[1024];
  fil_normalized(source, buffer);
  // MD5 selftests
  md5selftest();
  // cookie_get field extraction (tab-separated, 0-based)
  {
    char cbuf[8192];

    assertf(strcmp(cookie_get(cbuf, sizeof(cbuf), "a\tb\tc", 0), "a") == 0);
    assertf(strcmp(cookie_get(cbuf, sizeof(cbuf), "a\tb\tc", 1), "b") == 0);
    assertf(strcmp(cookie_get(cbuf, sizeof(cbuf), "a\tb\tc", 2), "c") == 0);
    // multi-char fields catch length/boundary bugs that 1-char fields hide
    assertf(strcmp(cookie_get(cbuf, sizeof(cbuf), "host\tx\t/path/to", 0),
                   "host") == 0);
    assertf(strcmp(cookie_get(cbuf, sizeof(cbuf), "host\tx\t/path/to", 2),
                   "/path/to") == 0);
    assertf(strcmp(cookie_get(cbuf, sizeof(cbuf), "a\t\tc", 1), "") ==
            0); // empty field
    assertf(strcmp(cookie_get(cbuf, sizeof(cbuf), "a\tb\tc", 9), "") ==
            0); // beyond last
  }
  // back_infostr()'s size trailer must not clobber the URL written before it.
  {
    static const struct {
      int code;
      const char *tag;
    } cases[] = {
        {200, "READY "},     {-1, "ERROR "},       {-2, "TIMEOUT "},
        {-3, "TOOSLOW "},    {400, "BADREQUEST "}, {403, "FORBIDDEN "},
        {404, "NOT FOUND "}, {500, "SERVERROR "},  {999, "ERROR(999)"},
    };

    const int ncases = (int) (sizeof(cases) / sizeof(cases[0]));
    const int n = 2000;
    lien_back *slots = calloct(n, sizeof(lien_back));
    char line[HTS_URLMAXSIZE * 4 + 1024];
    char expect[HTS_URLMAXSIZE * 4 + 1024];
    struct_back sb;
    int idx;

    memset(&sb, 0, sizeof(sb));
    sb.lnk = slots;
    sb.count = n;
    sb.ready = NULL;
    sb.ready_size_bytes = 0;
    for (idx = 0; idx < n; idx++) {
      lien_back *const slot = &slots[idx];

      slot->r.location = slot->location_buffer;
      slot->status = STATUS_READY;
      slot->r.statuscode = cases[idx % ncases].code;
      slot->r.size = idx;
      slot->r.totalsize = idx + 1;
      snprintf(slot->url_adr, sizeof(slot->url_adr), "http://h%d.example", idx);
      snprintf(slot->url_fil, sizeof(slot->url_fil), "/p/%d.html", idx);
    }
    for (idx = 0; idx < n; idx++) {
      line[0] = '\0';
      back_infostr(&sb, idx, 3, HTS_BUF(line));
      // Match exactly, because a presence check lets a partial clobber through.
      snprintf(expect, sizeof(expect),
               "%s\"http://h%d.example/p/%d.html\" " LLintP " " LLintP " ",
               cases[idx % ncases].tag, idx, idx, (LLint) idx,
               (LLint) (idx + 1));
      assertf(strcmp(line, expect) == 0);
    }
    // j&1 half and j=2: connect shows no URL, INFOSC has no space, 401 too
    {
      static const struct {
        int status, code, j;
        const char *expect;
      } by_status[] = {
          {STATUS_CONNECTING, 0, 1, "CONNECT "},
          {STATUS_WAIT_HEADERS, 0, 1, "INFOS \"http://h.example/p\" 7 8 "},
          {STATUS_CHUNK_WAIT, 0, 1, "INFOSC\"http://h.example/p\" 7 8 "},
          {STATUS_CHUNK_CR, 0, 1, "INFOSC\"http://h.example/p\" 7 8 "},
          {STATUS_TRANSFER, 0, 1, "RECEIVE \"http://h.example/p\" 7 8 "},
          {STATUS_READY, 401, 3, "FORBIDDEN \"http://h.example/p\" 7 8 "},
          {STATUS_READY, 200, 1, ""},
          {STATUS_TRANSFER, 0, 2, ""}};

      size_t k;

      for (k = 0; k < sizeof(by_status) / sizeof(by_status[0]); k++) {
        lien_back *const slot = &slots[0];

        slot->status = by_status[k].status;
        slot->r.statuscode = by_status[k].code;
        slot->r.size = 7;
        slot->r.totalsize = 8;
        snprintf(slot->url_adr, sizeof(slot->url_adr), "http://h.example");
        snprintf(slot->url_fil, sizeof(slot->url_fil), "/p");
        line[0] = '\0';
        back_infostr(&sb, 0, by_status[k].j, HTS_BUF(line));
        assertf(strcmp(line, by_status[k].expect) == 0);
      }
    }
    // Lock setters store 1, BACK_PINNED and 0
    back_set_locked(&sb, 0);
    assertf(slots[0].locked == 1);
    back_set_pinned(&sb, 0);
    assertf(slots[0].locked == BACK_PINNED);
    back_set_unlocked(&sb, 0);
    assertf(slots[0].locked == 0);
    // back_info()'s own status buffer must hold url_adr and url_fil together.
    {
      lien_back *const slot = &slots[0];
      const size_t adrlen = sizeof(slot->url_adr) - 8;
      const size_t fillen = sizeof(slot->url_fil) - 8;
      FILE *const fp = tmpfile();
      size_t got;

      assertf(fp != NULL);
      slot->status = STATUS_READY;
      slot->r.statuscode = 200;
      slot->r.size = 1;
      slot->r.totalsize = 2;
      memset(slot->url_adr, 'a', adrlen);
      slot->url_adr[adrlen] = '\0';
      slot->url_fil[0] = '/';
      memset(slot->url_fil + 1, 'b', fillen - 1);
      slot->url_fil[fillen] = '\0';
      back_info(&sb, 0, 3, fp);
      rewind(fp);
      got = fread(line, 1, sizeof(line) - 1, fp);
      line[got] = '\0';
      fclose(fp);
      snprintf(expect, sizeof(expect),
               "READY \"%s%s\" " LLintP " " LLintP " " LF, slot->url_adr,
               slot->url_fil, (LLint) 1, (LLint) 2);
      assertf(strcmp(line, expect) == 0);
    }
    freet(slots);
  }
  // fil_normalized() sorts the query and collapses "//" outside it.
  {
    char norm[256];

    assertf(strcmp(fil_normalized("/p?b=2&a=1&c=3", norm), "/p?a=1&b=2&c=3") ==
            0);
    assertf(strcmp(fil_normalized("/a//b", norm), "/a/b") == 0);
    // "//" is collapsed only before the query; inside the query it is kept
    assertf(strcmp(fil_normalized("/a//b?x=c//d", norm), "/a/b?x=c//d") == 0);
  }
  // give_mimext(): mime type -> file extension, bounded into the caller buffer.
  // Returns 1 when an extension was written, 0 otherwise.
  {
    char ext[16];

    assertf(give_mimext(HTS_BUF(ext), "image/gif") == 1);
    assertf(strcmp(ext, "gif") == 0);
    assertf(give_mimext(HTS_BUF(ext), "text/html") == 1);
    assertf(strcmp(ext, "html") == 0);
    assertf(give_mimext(HTS_BUF(ext), "no/such-mime-type") == 0);
    assertf(ext[0] == '\0');
    // an application/ type with no row: a short plain word, never a page's
    assertf(give_mimext(HTS_BUF(ext), "application/x-mp3") == 1);
    assertf(strcmp(ext, "mp3") == 0);
    assertf(give_mimext(HTS_BUF(ext), "application/7z") == 1);
    assertf(strcmp(ext, "7z") == 0);
    {
      static const char *const refused[] = {
          "application/x-html", "application/HTM",   "application/x-shtm",
          "application/x-xht",  "application/x-xml", "application/x-svg",
          "application/svgz",   "application/x-xsl", "application/x-mht",
          "application/x-htm.", "application/x-a/b", "application/.."};
      size_t i;

      for (i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        ext[0] = 'X';
        assertf(give_mimext(HTS_BUF(ext), refused[i]) == 0);
        assertf(ext[0] == '\0');
      }
    }
    // a browser's extension: table, short plain subtype, else bin
    {
      static const struct {
        const char *mime, *body, *ext;
        hts_ext_kind kind;
      } rows[] = {
          {"text/csv", "", "csv", HTS_EXT_SUBTYPE},
          {"text/x-diff", "", "diff", HTS_EXT_SUBTYPE},
          {"image/png", "", "png", HTS_EXT_TYPE},
          {"application/vnd.api+json", "", "json", HTS_EXT_GENERIC},
          {"application/vnd.foo+xml", "", "xml", HTS_EXT_GENERIC},
          {"application/xhtml+xml", "", "xhtml", HTS_EXT_SUBTYPE},
          {"application/vnd.foo", "", "bin", HTS_EXT_GENERIC},
          {"application/x-json+zip", "", "bin", HTS_EXT_GENERIC},
          {"text/x-html", "", "bin", HTS_EXT_GENERIC},
          {"text/x-ndjson", "", "bin", HTS_EXT_GENERIC},
          {"unknown/unknown", "", "html", HTS_EXT_TYPE},
          {"", "", "html", HTS_EXT_TYPE},
          {"unknown/unknown", "<p>hi", "html", HTS_EXT_TYPE},
          {"unknown/unknown", " \r\n<HTML>", "html", HTS_EXT_TYPE},
          {"unknown/unknown", "<!-- x -->", "html", HTS_EXT_TYPE},
          {"unknown/unknown", "\xef\xbb\xbf<html>", "html", HTS_EXT_TYPE},
          {"unknown/unknown", "<html", "txt", HTS_EXT_TYPE},
          {"unknown/unknown", "<pre>x", "txt", HTS_EXT_TYPE},
          {"unknown/unknown", "hello <script>", "txt", HTS_EXT_TYPE},
          {"unknown/unknown", "\xef\xbb\xbfhello", "txt", HTS_EXT_TYPE},
          {"unknown/unknown", "<?xml version", "xml", HTS_EXT_TYPE},
          {"unknown/unknown", "%PDF-1.4", "pdf", HTS_EXT_TYPE},
          {"unknown/unknown", "\x89PNG\r\n\x1a\n", "png", HTS_EXT_TYPE},
          {"unknown/unknown", "ab\x01", "bin", HTS_EXT_GENERIC},
          {"text/csv", "<html>", "csv", HTS_EXT_SUBTYPE},
          {"text/X-CSV", "", "csv", HTS_EXT_SUBTYPE},
          {"text/x-abcd", "", "abcd", HTS_EXT_SUBTYPE},
          {"text/x-abcde", "", "bin", HTS_EXT_GENERIC},
          {"text/php", "", "bin", HTS_EXT_GENERIC},
          {"text/x-php5", "", "bin", HTS_EXT_GENERIC},
          {"application/aspx", "", "bin", HTS_EXT_GENERIC},
          {"application/x-cgi", "", "bin", HTS_EXT_GENERIC},
          {"application/javascript", "", "js", HTS_EXT_TYPE},
          {"application/ecmascript", "", "js", HTS_EXT_TYPE},
          {"audio/mpegurl", "", "m3u", HTS_EXT_TYPE},
          {"application/x-mpegurl", "", "m3u", HTS_EXT_TYPE},
          {"application/vnd.apple.mpegurl", "", "m3u8", HTS_EXT_TYPE},
      };

      size_t i;

      for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        ext[0] = 'X';
        assertf(hts_mime_browser_ext(HTS_BUF(ext), rows[i].mime,
                                     hts_span_of(rows[i].body)) ==
                rows[i].kind);
        assertf(strcmp(ext, rows[i].ext) == 0);
      }
    }
    // modern web formats -> extension. Avoid MIME types the
    // application/<=4-char-subtype fallback could fabricate without a row.
    assertf(give_mimext(HTS_BUF(ext), "image/webp") == 1);
    assertf(strcmp(ext, "webp") == 0);
    assertf(give_mimext(HTS_BUF(ext), "application/manifest+json") == 1);
    assertf(strcmp(ext, "webmanifest") == 0);
    assertf(give_mimext(HTS_BUF(ext), "font/woff2") == 1);
    assertf(strcmp(ext, "woff2") == 0);
  }
  // convtolower(): lower-cases into the caller buffer (bounded by its size).
  {
    char low[64];

    assertf(strcmp(convtolower(HTS_BUF(low), "ABC/Def.HTML"), "abc/def.html") ==
            0);
  }
  // get_httptype_sized() writes a long MIME type (73 chars for OOXML) whole.
  {
    httrackp *opt = hts_create_opt();
    htsblk r; // write into the real struct field, not a stand-in

    assertf(opt != NULL);
    // a long MIME (Office OOXML reaches 73 chars) must fit htsblk.contenttype
    // whole: a [64] field would make this bounded copy abort.
    assertf(get_httptype_sized(opt, r.contenttype, sizeof(r.contenttype),
                               "deck.pptx", 0) == 1);
    assertf(strcmp(r.contenttype,
                   "application/vnd.openxmlformats-officedocument."
                   "presentationml.presentation") == 0);
    assertf(get_httptype_sized(opt, r.contenttype, sizeof(r.contenttype),
                               "x.gif", 0) == 1);
    assertf(strcmp(r.contenttype, "image/gif") == 0);
    // modern extensions map back to their MIME type
    assertf(get_httptype_sized(opt, r.contenttype, sizeof(r.contenttype),
                               "x.webp", 0) == 1);
    assertf(strcmp(r.contenttype, "image/webp") == 0);
    assertf(get_httptype_sized(opt, r.contenttype, sizeof(r.contenttype),
                               "app.wasm", 0) == 1);
    assertf(strcmp(r.contenttype, "application/wasm") == 0);
    assertf(get_httptype_sized(opt, r.contenttype, sizeof(r.contenttype),
                               "mod.mjs", 0) == 1);
    assertf(strcmp(r.contenttype, "text/javascript") == 0);
    // no extension and flag==0: nothing written, returns 0
    assertf(get_httptype_sized(opt, r.contenttype, sizeof(r.contenttype),
                               "noextfile", 0) == 0);
    assertf(r.contenttype[0] == '\0');
    // no extension and flag==1: octet-stream fallback, returns 1
    assertf(get_httptype_sized(opt, r.contenttype, sizeof(r.contenttype),
                               "noextfile", 1) == 1);
    assertf(strcmp(r.contenttype, "application/octet-stream") == 0);
    // a 0 return still clears a stale buffer, unmatched rule loaded or not
    {
      static const char *const fils[] = {"noextfile", "", "/x.zzz"};
      size_t k;

      for (k = 0; k < sizeof(fils) / sizeof(fils[0]); k++) {
        StringCopy(opt->mimedefs, k == 2 ? "\ncgi=text/html\n" : "\n");
        memset(r.contenttype, 'X', sizeof(r.contenttype) - 1);
        r.contenttype[sizeof(r.contenttype) - 1] = '\0';
        assertf(get_httptype_sized(opt, r.contenttype, sizeof(r.contenttype),
                                   fils[k], 0) == 0);
        assertf(r.contenttype[0] == '\0');
      }
      StringCopy(opt->mimedefs, "\n");
    }
    // empty fil: no extension to scan; must not over-read before the string.
    // flag==0 -> 0 (nothing written), flag==1 -> octet-stream.
    assertf(get_httptype_sized(opt, r.contenttype, sizeof(r.contenttype), "",
                               0) == 0);
    assertf(r.contenttype[0] == '\0');
    assertf(get_httptype_sized(opt, r.contenttype, sizeof(r.contenttype), "",
                               1) == 1);
    assertf(strcmp(r.contenttype, "application/octet-stream") == 0);
    // a user --assume rule with an empty value matches but writes nothing:
    // get_userhttptype returns 1 with the buffer empty, so get_httptype_sized
    // must still report 0 (callers test the return like the old
    // strnotempty(s)).
    StringCopy(opt->mimedefs, "\ncgi=\n");
    assertf(get_httptype_sized(opt, r.contenttype, sizeof(r.contenttype),
                               "/x.cgi", 0) == 0);
    assertf(r.contenttype[0] == '\0');
    StringCopy(opt->mimedefs, "\ncgi=text/html\n");
    assertf(get_httptype_sized(opt, r.contenttype, sizeof(r.contenttype),
                               "/x.cgi", 0) == 1);
    assertf(strcmp(r.contenttype, "text/html") == 0);
    hts_free_opt(opt);
  }
  // adr_normalized_sized(): bounded host normalization (passthrough when
  // already normal).
  {
    char n[HTS_URLMAXSIZE];

    assertf(strcmp(adr_normalized_sized("example.com", n, sizeof(n)),
                   "example.com") == 0);
  }
  // standard_name(): builds "<name><md5?>.<ext>" into a bounded buffer. The md5
  // is appended (4 chars) only when the URL has a query string (see url_md5),
  // so test both; pin the structure (name + ext, lengths), not the md5 chars.
  {
    char b[HTS_URLMAXSIZE * 2];
    const char *nom = "index.html"; // name part
    const char *dot = nom + 5;      // points at ".html"
    size_t len;

    // no query -> no md5: "index" + ".html"
    standard_name(HTS_BUF(b), dot, nom, "http://example.com/index.html", 0);
    assertf(strcmp(b, "index.html") == 0);
    // query -> 4 md5 chars between name and ext: "index" + md5(4) + ".html"
    standard_name(HTS_BUF(b), dot, nom, "http://example.com/index.html?v=1", 0);
    len = strlen(b);
    assertf(len == 5 + 4 + 5);
    assertf(strncmp(b, "index", 5) == 0);
    assertf(strcmp(b + len - 5, ".html") == 0);
    // short names: name kept (<=8), the extension is clamped to 3 -> ".htm"
    standard_name(HTS_BUF(b), dot, nom, "http://example.com/index.html?v=1", 1);
    len = strlen(b);
    assertf(len == 5 + 4 + 4);
    assertf(strcmp(b + len - 4, ".htm") == 0);
    // short names with a >8-char name: the name is clamped to 8 ("indexpag")
    {
      const char *lnom = "indexpage.html";
      const char *ldot = lnom + 9; // points at ".html"

      standard_name(HTS_BUF(b), ldot, lnom,
                    "http://example.com/indexpage.html?v=1", 1);
      len = strlen(b);
      assertf(len == 8 + 4 + 4);
      assertf(strncmp(b, "indexpag", 8) == 0);
      assertf(strcmp(b + len - 4, ".htm") == 0);
    }
    // a buffer too small for it all drops the extension, then the md5, but
    // keeps a name byte: never a cut extension, never a new dotfile
    {
      const char *const q = "http://example.com/index.html?v=1";
      const char *const nq = "http://example.com/index.html";
      const char *const dotf = ".htaccess";
      char sml[16];

      standard_name(HTS_BUF_N(sml, 1), dot, nom, q, 0);
      assertf(strcmp(sml, "") == 0);
      standard_name(HTS_BUF_N(sml, 2), dot, nom, q, 0);
      assertf(strcmp(sml, "i") == 0);
      standard_name(HTS_BUF_N(sml, 6), dot, nom, q, 0);
      assertf(strcmp(sml, "i3860") == 0); // md5("v=1") starts 3860
      standard_name(HTS_BUF_N(sml, 6), dot, nom, nq, 0);
      assertf(strcmp(sml, "index") == 0);
      standard_name(HTS_BUF_N(sml, 7), dot, nom, nq, 0);
      assertf(strcmp(sml, "i.html") == 0);
      standard_name(HTS_BUF_N(sml, 5), dot, nom, nq, 1);
      assertf(strcmp(sml, "inde") == 0);
      standard_name(HTS_BUF_N(sml, 6), dot, nom, nq, 1);
      assertf(strcmp(sml, "i.htm") == 0);
      standard_name(HTS_BUF_N(sml, 4), dotf, dotf, dotf, 0);
      assertf(strcmp(sml, "hta") == 0);
      standard_name(HTS_BUF(sml), dotf, dotf, dotf, 0);
      assertf(strcmp(sml, ".htaccess") == 0);
    }
  }
  // longfile_to_83(): single-name 8-3 (mode 1) / ISO9660 (mode 2) conversion;
  // uppercases, clamps the name (8 / 31) and the extension (3). It rewrites
  // 'save' in place, so pass a mutable array.
  {
    char n83[256];

    {
      char save[] = "longfilename.html";

      longfile_to_83(1, HTS_BUF(n83), save); // 8-3: name->8, ext->3
      assertf(strcmp(n83, "LONGFILE.HTM") == 0);
    }
    {
      char save[] = "longfilename.html";

      // exact fit: 12 chars + NUL
      longfile_to_83(1, HTS_BUF_N(n83, sizeof("LONGFILE.HTM")), save);
      assertf(strcmp(n83, "LONGFILE.HTM") == 0);
    }
    {
      char save[] = "longfilename.html";

      longfile_to_83(2, HTS_BUF(n83), save); // ISO9660: name->31, ext->3
      assertf(strcmp(n83, "LONGFILENAME.HTM") == 0);
    }
    { // sanitization: leading '.'->'_', interior dots
      char save[] = ".a b.c.d e"; // collapse to '_', spaces/specials -> '_'
                                  // (only the last dot stays as the separator)
      longfile_to_83(1, HTS_BUF(n83), save);
      assertf(strcmp(n83, "_A_B_C.D_E") == 0);
    }
  }
  // long_to_83(): per-segment 8-3 conversion of a whole path.
  {
    char n83[HTS_URLMAXSIZE * 2];
    char save[] = "dir/longfilename.html";

    long_to_83(1, HTS_BUF(n83), save);
    assertf(strcmp(n83, "DIR/LONGFILE.HTM") == 0);
    { // exact fit: 16 chars plus the NUL
      char fit[sizeof("DIR/LONGFILE.HTM")];

      long_to_83(1, HTS_BUF(fit), save);
      assertf(strcmp(fit, "DIR/LONGFILE.HTM") == 0);
    }
  }
  // lienrelatif(): relative path from the directory of curr_fil to link.
  {
    char s[HTS_URLMAXSIZE * 2];

    // same directory -> just the basename
    assertf(lienrelatif(HTS_BUF(s), "dir/page.html", "dir/index.html") == 0);
    assertf(strcmp(s, "page.html") == 0);
    // link one level up -> a "../" prefix
    assertf(lienrelatif(HTS_BUF(s), "a.html", "dir/index.html") == 0);
    assertf(strcmp(s, "../a.html") == 0);
    // an empty current path: the trim used to walk off the front of it, which
    // "?x" reaches too because the query pre-pass hands on the part before it
    assertf(lienrelatif(HTS_BUF(s), "dir/page.html", "") == 0);
    assertf(strcmp(s, "dir/page.html") == 0);
    assertf(lienrelatif(HTS_BUF(s), "dir/page.html", "?x") == 0);
    assertf(strcmp(s, "dir/page.html") == 0);
  }
}

/* Poison dst, then empty it, so a write-nothing implementation cannot pass. */
static void reset_dst(hts_buf dst, size_t *used) {
  memset(dst.p, '#', dst.size);
  dst.p[0] = '\0';
  *used = 0;
}

/* contenttype abuts msg and is poisoned to catch an off-by-one NUL. */
static hts_boolean blk_neighbours_intact(const htsblk *r) {
  return r->contenttype[0] == '#' && r->statuscode == 1234;
}

/* Self-tests for the htssafe.h bounded string ops.
   Returns 0 if every bounded operation behaved correctly, 1 otherwise.
   The abort-on-overflow guarantee is checked separately by the "overflow"
   sub-mode (it aborts the process by design). */
static int string_safety_selftests(void) {
  char buf[16];

  /* strcpybuff into a sized array: exact copy */
  strcpybuff(buf, "abc");
  if (strcmp(buf, "abc") != 0)
    return 1;

  /* strcatbuff append within capacity */
  strcatbuff(buf, "de");
  if (strcmp(buf, "abcde") != 0)
    return 1;

  /* strncatbuff appends at most N source chars */
  strcpybuff(buf, "ab");
  strncatbuff(buf, "cdef", 2);
  if (strcmp(buf, "abcd") != 0)
    return 1;

  /* A decayed source has no known capacity, so the whole tail must land; a
     sizeof(char*) capacity would abort here instead. */
  {
    char src[32] = "0123456789abcdefghij";
    char dst[32];

    strcpybuff(dst, src + 1);
    if (strcmp(dst, "123456789abcdefghij") != 0)
      return 1;
  }

  /* Truncating append: stops at N without aborting, what the status-message
     call sites rely on. */
  {
    char dst[10]; /* never sizeof(char*), or MSVC reads it as a pointer */

    dst[0] = '\0';
    strncatbuff(dst, "abcdefghijkl", sizeof(dst) - 1);
    if (strcmp(dst, "abcdefghi") != 0)
      return 1;
  }

  /* strlcpybuff: explicit-capacity copy into a pointer destination, the form
     the migration moves toward */
  {
    char storage[8];
    char *const p = storage;

    strlcpybuff(p, "hello", sizeof(storage));
    if (strcmp(p, "hello") != 0)
      return 1;
  }

  /* strcpybuff's unchecked pointer-destination fallback must still copy.
     C11 mode has no fallback. */
#ifndef HTS_BUFF_C11_
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattribute-warning"
#endif
  {
    char storage[8];
    char *const p = storage;

    strcpybuff(p, "ptr");
    if (strcmp(p, "ptr") != 0)
      return 1;
  }
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#endif

  /* htsbuff: bounded builder over a fixed array (append, truncating append,
     reset, and length tracking) */
  {
    char dst[8];
    htsbuff b = htsbuff_array(dst);

    htsbuff_cat(&b, "ab");
    htsbuff_cat(&b, "cd");
    if (strcmp(htsbuff_str(&b), "abcd") != 0 || b.len != 4)
      return 1;

    htsbuff_catn(&b, "efghij", 2); /* append at most 2 */
    if (strcmp(htsbuff_str(&b), "abcdef") != 0)
      return 1;

    htsbuff_cpy(&b, "xyz"); /* reset */
    if (strcmp(htsbuff_str(&b), "xyz") != 0 || b.len != 3)
      return 1;

    htsbuff_catc(&b, '!'); /* single character */
    if (strcmp(htsbuff_str(&b), "xyz!") != 0 || b.len != 4)
      return 1;
  }

  /* boundary: filling to exactly cap-1 must succeed (one more aborts, which the
     overflow-buff mode checks) */
  {
    char d2[4];
    htsbuff c = htsbuff_array(d2);

    htsbuff_cat(&c, "abc");
    if (strcmp(htsbuff_str(&c), "abc") != 0 || c.len != 3)
      return 1;
  }

  /* sprintfbuff: truncate-and-report. Must never abort (its callers format
     remote banners) nor write past the array, which the canary catches. */
  {
    struct {
      char dst[8];
      char canary[8];
    } s;

    const char *const big = "0123456789abcdefghijklmnopqrstuvwxyz";

    /* repoison before every call, or an implementation that measures first and
       writes nothing "passes" the truncating cases on the previous content */
    memset(&s, '#', sizeof(s));
    if (!sprintfbuff(s.dst, "%s-%d", "ab", 42) || strcmp(s.dst, "ab-42") != 0)
      return 1;

    /* exact fit: 7 characters plus the NUL */
    memset(s.dst, '#', sizeof(s.dst));
    if (!sprintfbuff(s.dst, "%s", "1234567") || strcmp(s.dst, "1234567") != 0)
      return 1;

    /* one over, then far over: truncated to the prefix, terminated, reported */
    memset(s.dst, '#', sizeof(s.dst));
    if (sprintfbuff(s.dst, "%s", "12345678") || strcmp(s.dst, "1234567") != 0)
      return 1;
    memset(s.dst, '#', sizeof(s.dst));
    if (sprintfbuff(s.dst, "%s", big) || strcmp(s.dst, "0123456") != 0)
      return 1;

    /* explicit-capacity form, down to the degenerate size 1 */
    {
      char *const p = s.dst;

      memset(s.dst, '#', sizeof(s.dst));
      if (slprintfbuff(p, 1, "%s", "x") || p[0] != '\0')
        return 1;
      memset(s.dst, '#', sizeof(s.dst));
      if (!slprintfbuff(p, sizeof(s.dst), "%s", "ok") || strcmp(p, "ok") != 0)
        return 1;
    }

    if (memcmp(s.canary, "########", sizeof(s.canary)) != 0)
      return 1;
  }

  /* Each case resets the destination so a no-op cannot pass (#1685). */
  {
    struct {
      char dst[8];
      char canary[8];
    } s;

    const char *const big = "0123456789abcdefghijklmnopqrstuvwxyz";
    size_t used;

    memset(&s, '#', sizeof(s));

    /* well under capacity: the cursor lands on the new end */
    reset_dst(HTS_BUF(s.dst), &used);
    slcatprintfbuff_clip(s.dst, sizeof(s.dst), &used, "%s-%d", "ab", 42);
    if (strcmp(s.dst, "ab-42") != 0 || used != 5)
      return 1;

    /* a second append continues where the cursor left it */
    slcatprintfbuff_clip(s.dst, sizeof(s.dst), &used, "%s", "xy");
    if (strcmp(s.dst, "ab-42xy") != 0 || used != 7)
      return 1;

    /* exact fit: capacity - 1 characters plus the NUL */
    reset_dst(HTS_BUF(s.dst), &used);
    slcatprintfbuff_clip(s.dst, sizeof(s.dst), &used, "%s", "1234567");
    if (strcmp(s.dst, "1234567") != 0 || used != 7)
      return 1;

    /* one over, then far over: clipped to the prefix and terminated. The
       expected bytes differ between the two, so a write-nothing implementation
       cannot pass on the leftovers. */
    reset_dst(HTS_BUF(s.dst), &used);
    slcatprintfbuff_clip(s.dst, sizeof(s.dst), &used, "%s", "12345678");
    if (strcmp(s.dst, "1234567") != 0 || used != 7)
      return 1;
    reset_dst(HTS_BUF(s.dst), &used);
    slcatprintfbuff_clip(s.dst, sizeof(s.dst), &used, "%s", big);
    if (strcmp(s.dst, "0123456") != 0 || used != 7)
      return 1;

    /* a full destination takes nothing more and the cursor stays put */
    slcatprintfbuff_clip(s.dst, sizeof(s.dst), &used, "%s", "zz");
    if (strcmp(s.dst, "0123456") != 0 || used != 7)
      return 1;

    if (memcmp(s.canary, "########", sizeof(s.canary)) != 0)
      return 1;
  }

  /* strclipbuff: truncate-and-report, never abort. Same canary shape; the
     destination is poisoned before every call so a case cannot pass on the
     previous one's bytes. */
  {
    struct {
      char dst[8];
      char canary[8];
    } s;

    memset(&s, '#', sizeof(s));
    /* well under capacity: no padding, nothing eaten off the end */
    memset(s.dst, '#', sizeof(s.dst));
    if (!strclipbuff(s.dst, sizeof(s.dst), "abc") || strcmp(s.dst, "abc") != 0)
      return 1;

    /* exact fit: capacity - 1 characters plus the NUL */
    memset(s.dst, '#', sizeof(s.dst));
    if (!strclipbuff(s.dst, sizeof(s.dst), "1234567") ||
        strcmp(s.dst, "1234567") != 0)
      return 1;

    /* These expected bytes differ from the case above, so leftovers fail. */
    memset(s.dst, '#', sizeof(s.dst));
    if (strclipbuff(s.dst, sizeof(s.dst), "abcdefgh") ||
        strcmp(s.dst, "abcdefg") != 0)
      return 1;
    memset(s.dst, '#', sizeof(s.dst));
    if (strclipbuff(s.dst, sizeof(s.dst), "0123456789abcdef") ||
        strcmp(s.dst, "0123456") != 0)
      return 1;

    /* degenerate capacity 1: only the NUL fits. Capacity 2 pins the boundary
       between that and the sizes above: one character plus the NUL. */
    memset(s.dst, '#', sizeof(s.dst));
    if (strclipbuff(s.dst, 1, "x") || s.dst[0] != '\0')
      return 1;
    memset(s.dst, '#', sizeof(s.dst));
    if (strclipbuff(s.dst, 2, "yz") || strcmp(s.dst, "y") != 0)
      return 1;

    /* the empty string fits any non-zero capacity */
    memset(s.dst, '#', sizeof(s.dst));
    if (!strclipbuff(s.dst, sizeof(s.dst), "") || s.dst[0] != '\0')
      return 1;

    /* a byte over 0x7f must not end the copy early */
    memset(s.dst, '#', sizeof(s.dst));
    if (!strclipbuff(s.dst, sizeof(s.dst), "\xff\xfe") ||
        strcmp(s.dst, "\xff\xfe") != 0)
      return 1;

    if (memcmp(s.canary, "########", sizeof(s.canary)) != 0)
      return 1;
  }

  /* htsblk_failf: clips a reason quoted from a remote reply into msg[] and
     touches nothing else in the block */
  {
    htsblk r;
    char expect[sizeof(r.msg)];
    char big[4 * sizeof(r.msg)];

    memset(&r, 0, sizeof(r));
    memset(r.contenttype, '#', sizeof(r.contenttype));
    r.statuscode = 1234;

    memset(r.msg, '#', sizeof(r.msg));
    htsblk_failf(&r, "PASV incorrect: %s", "220 ok");
    if (strcmp(r.msg, "PASV incorrect: 220 ok") != 0 ||
        !blk_neighbours_intact(&r))
      return 1;

    /* exact fit: capacity - 1 characters plus the NUL */
    memset(expect, 'y', sizeof(expect) - 1);
    expect[sizeof(expect) - 1] = '\0';
    memcpy(expect, "Bad password: ", sizeof("Bad password: ") - 1);
    memset(r.msg, '#', sizeof(r.msg));
    htsblk_failf(&r, "%s", expect);
    if (strcmp(r.msg, expect) != 0 || !blk_neighbours_intact(&r))
      return 1;

    /* far over: the expected bytes differ from the cases above, so writing
       nothing cannot pass on the leftovers */
    memset(big, 'z', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    memset(expect, 'z', sizeof(expect) - 1);
    expect[sizeof(expect) - 1] = '\0';
    memcpy(expect, "Bad user name: ", sizeof("Bad user name: ") - 1);

    memset(r.msg, '#', sizeof(r.msg));
    htsblk_failf(&r, "Bad user name: %s", big);
    if (strcmp(r.msg, expect) != 0 || !blk_neighbours_intact(&r))
      return 1;
  }

  /* StringCatN/StringSetLength must eval SIZE once: (n_eval++, V) leaves
     n_eval == 2 on a double-eval macro. */
  {
    String s = STRING_EMPTY;
    int n_eval = 0;

    StringCat(s, "hello");
    StringCatN(s, "world", (n_eval++, 3)); /* strlen>SIZE so the clamp runs */
    if (n_eval != 1 || strcmp(StringBuff(s), "hellowor") != 0) {
      StringFree(s);
      return 1;
    }

    n_eval = 0;
    StringSetLength(s, (n_eval++, 5));
    if (n_eval != 1 || StringLength(s) != 5) {
      StringFree(s);
      return 1;
    }
    StringFree(s);
  }

  /* Each String macro evaluates its String arguments once: every s[(i++, N)]
     counts one evaluation. */
  {
    String s[2] = {STRING_EMPTY, STRING_EMPTY};
    int i = 0, j = 0, bad;

    StringInit(s[(i++, 0)]);
    StringRoomTotal(s[(i++, 0)], 8);
    StringRoom(s[(i++, 0)], 8);
    StringClear(s[(i++, 0)]);
    StringMemcpy(s[(i++, 0)], "ab", 2);
    StringMemcat(s[(i++, 0)], "cd", 2);
    StringCopyN(s[(i++, 0)], "abcd", 3);
    StringCopy(s[(i++, 0)], "wxyz");
    StringCopyS(s[(i++, 1)], s[(j++, 0)]);
    StringSetLength(s[(i++, 1)], 3);
    StringPopRight(s[(i++, 1)]);
    bad = StringRight(s[(i++, 1)], 1) != 'x';
    StringRightRW(s[(i++, 1)], 1) = 'X';
    StringSetBuffer(s[(i++, 0)], StringAcquire(&s[(j++, 1)]));
    bad |= strcmp(StringBuff(s[0]), "wX") != 0 || StringBuff(s[1]) != NULL;
    StringFree(s[(i++, 0)]);
    bad |= StringBuff(s[0]) != NULL;
    if (bad || i != 15 || j != 2) {
      printf("  FAIL: a String macro evaluated its String %d/15 %d/2 times\n",
             i, j);
      return 1;
    }
  }

  /* StringSubRW still reads/writes after dropping its duplicate definition. */
  {
    String s = STRING_EMPTY;

    StringCat(s, "abc");
    StringSubRW(s, 1) = 'X';
    if (StringSub(s, 1) != 'X' || strcmp(StringBuff(s), "aXc") != 0) {
      StringFree(s);
      return 1;
    }
    StringFree(s);
  }

  return 0;
}

/* The value stored under key #i. */
static long hashtable_value(size_t i) {
  return (long) i * 1664525 + 1013904223;
}

/* Key #i: line i of the file, or a generated URL when there is no file. */
static const char *hashtable_key(hts_buf buffer, const char **strings, size_t i,
                                 long expected) {
  if (strings != NULL)
    return strings[i];
  snprintf(buffer.p, buffer.size,
           "http://www.example.com/website/sample/for/hashtable/"
           "%ld/index.html?foo=%ld&bar",
           (long) i, expected);
  return buffer.p;
}

static int st_hashtable(httrackp *opt, int argc, char **argv) {
  char *snum;
  unsigned long count = 0;
  const char *const names[] = {
      "",        "add",         "delete",        "dry-add",
      "dry-del", "test-exists", "test-not-exist"};

  const struct {
    enum {
      DO_END,
      DO_ADD,
      DO_DEL,
      DO_DRY_ADD,
      DO_DRY_DEL,
      TEST_ADD,
      TEST_DEL
    } type;

    size_t modulus;
    size_t offset;
  } bench[] = {{DO_ADD, 4, 0},     /* add 4/0 */
               {TEST_ADD, 4, 0},   /* check 4/0 */
               {TEST_DEL, 4, 1},   /* check 4/1 */
               {TEST_DEL, 4, 2},   /* check 4/2 */
               {TEST_DEL, 4, 3},   /* check 4/3 */
               {DO_DRY_DEL, 4, 1}, /* del 4/1 */
               {DO_DRY_DEL, 4, 2}, /* del 4/2 */
               {DO_DRY_DEL, 4, 3}, /* del 4/3 */
               {DO_ADD, 4, 1},     /* add 4/1 */
               {DO_DRY_ADD, 4, 1}, /* add 4/1 */
               {TEST_ADD, 4, 0},   /* check 4/0 */
               {TEST_ADD, 4, 1},   /* check 4/1 */
               {TEST_DEL, 4, 2},   /* check 4/2 */
               {TEST_DEL, 4, 3},   /* check 4/3 */
               {DO_ADD, 4, 2},     /* add 4/2 */
               {DO_DRY_DEL, 4, 3}, /* del 4/3 */
               {DO_ADD, 4, 3},     /* add 4/3 */
               {DO_DEL, 4, 3},     /* del 4/3 */
               {TEST_ADD, 4, 0},   /* check 4/0 */
               {TEST_ADD, 4, 1},   /* check 4/1 */
               {TEST_ADD, 4, 2},   /* check 4/2 */
               {TEST_DEL, 4, 3},   /* check 4/3 */
               {DO_DEL, 4, 0},     /* del 4/0 */
               {DO_DEL, 4, 1},     /* del 4/1 */
               {DO_DEL, 4, 2},     /* del 4/2 */
               /* empty here */
               {TEST_DEL, 1, 0},  /* check */
               {DO_ADD, 4, 0},    /* add 4/0 */
               {DO_ADD, 4, 1},    /* add 4/1 */
               {DO_ADD, 4, 2},    /* add 4/2 */
               {DO_DEL, 42, 0},   /* add 42/0 */
               {TEST_DEL, 42, 0}, /* check 42/0 */
               {TEST_ADD, 42, 2}, /* check 42/2 */
               {DO_END}};

  char *buff = NULL;
  const char **strings = NULL;

  basic_selftests();
  if (argc < 1) {
    fprintf(stderr, "hashtable: needs a count or a file\n");
    exit(EXIT_FAILURE);
  }
  snum = strdupt(argv[0]);

  /* produce random patterns, or read from a file */
  if (sscanf(snum, "%lu", &count) != 1) {
    const LLint fs = fsize(snum);
    /* one width for the buffer and the walk below: a 64-bit size wraps
       malloct() short while the loop still counts to the real end */
    const size_t size = fs >= 0 ? llint_to_size_t(fs) : (size_t) -1;
    FILE *fp = size != (size_t) -1 ? fopen(snum, "rb") : NULL;
    if (fp != NULL) {
      buff = malloct(size);
      if (buff != NULL && hts_fread_exact(buff, size, fp)) {
        size_t capa = 0;
        size_t i, last;
        for (i = 0, last = 0, count = 0; i < size; i++) {
          if (buff[i] == 10 || buff[i] == 0) {
            buff[i] = '\0';
            if (capa == count) {
              if (capa == 0) {
                capa = 16;
              } else {
                capa <<= 1;
              }
              strings = (const char **) realloct((void *) strings,
                                                 capa * sizeof(char *));
              assertf(strings != NULL);
            }
            strings[count++] = &buff[last];
            last = i + 1;
          }
        }
      }
      fclose(fp);
    }
  }

  /* successfully read */
  if (count > 0) {
    coucal hashtable = coucal_new(0);
    size_t loop;
    for (loop = 0; bench[loop].type != DO_END; loop++) {
      size_t i;
      for (i = bench[loop].offset; i < (size_t) count;
           i += bench[loop].modulus) {
        int result = 0; /* no final else: an unknown type reports failure */
        char buffer[256];
        const long expected = hashtable_value(i);
        const char *const name =
            hashtable_key(HTS_BUF(buffer), strings, i, expected);
        if (bench[loop].type == DO_ADD || bench[loop].type == DO_DRY_ADD) {
          size_t k;
          result = coucal_write(hashtable, name, (uintptr_t) expected);
          for (k = 0; k < /* stash_size*2 */ 32; k++) {
            (void) coucal_write(hashtable, name, (uintptr_t) expected);
          }
          /* revert logic */
          if (bench[loop].type == DO_DRY_ADD) {
            result = result ? 0 : 1;
          }
        } else if (bench[loop].type == DO_DEL ||
                   bench[loop].type == DO_DRY_DEL) {
          size_t k;
          result = coucal_remove(hashtable, name);
          for (k = 0; k < /* stash_size*2 */ 32; k++) {
            (void) coucal_remove(hashtable, name);
          }
          /* revert logic */
          if (bench[loop].type == DO_DRY_DEL) {
            result = result ? 0 : 1;
          }
        } else if (bench[loop].type == TEST_ADD ||
                   bench[loop].type == TEST_DEL) {
          intptr_t value = -1;
          result = coucal_readptr(hashtable, name, &value);
          if (bench[loop].type == TEST_ADD && result && value != expected) {
            fprintf(stderr, "value failed for %s (expected %ld, got %ld)\n",
                    name, (long) expected, (long) value);
            exit(EXIT_FAILURE);
          }
          /* revert logic */
          if (bench[loop].type == TEST_DEL) {
            result = result ? 0 : 1;
          }
        }
        if (!result) {
          fprintf(stderr,
                  "failed %s{%d/+%d} test on loop %ld"
                  " at offset %ld for %s\n",
                  names[bench[loop].type], (int) bench[loop].modulus,
                  (int) bench[loop].offset, (long) loop, (long) i, name);
          exit(EXIT_FAILURE);
        }
      }
    }
    coucal_delete(&hashtable);
    fprintf(stderr, "all hashtable tests were successful!\n");
  } else {
    fprintf(stderr, "Malformed number\n");
    exit(EXIT_FAILURE);
  }
  freet(buff);
  freet(strings);
  freet(snum);
  return 0;
}

static int st_strsafe(httrackp *opt, int argc, char **argv) {
  if (argc >= 1 && strncmp(argv[0], "overflow", 8) == 0) {
    /* The source comes from argv so the compiler cannot see its length. */
    /* Not sizeof(char*), because MSVC's array-vs-pointer check reads an ILP32
       char[4] as a pointer and skips the bound. */
    char small[6];
    const char *const src = (argc >= 2) ? argv[1] : "overflowing";

    if (strcmp(argv[0], "overflow-buff") == 0) {
      htsbuff b = htsbuff_array(small);

      htsbuff_cat(&b, src);
    } else if (strcmp(argv[0], "overflow-src") == 0) {
      /* Array source with no NUL: its capacity still comes from sizeof(), so
         the bounded strlen aborts rather than running off the array. */
      char nonul[6]; /* never sizeof(char*), per the note above */
      char big[64];

      memset(nonul, src[0], sizeof(nonul));
      strcpybuff(big, nonul);
    } else {
      strcpybuff(small, src);
    }
    printf("strsafe: NOT aborted\n"); /* must be unreachable */
    return 1;
  } else {
    const int err = string_safety_selftests();

    printf("strsafe: %s\n", err ? "FAIL" : "OK");
    return err;
  }
}

/* Wide enough that a capacity still fitting a size_t makes capa*width wrap. */
typedef struct {
  char pad[4096];
} arrays_wide_t;

/* Returns 0 when htsarrays.h growth always reached the requested room. */
static int array_growth_selftests(void) {
  TypedArray(char) a = EMPTY_TYPED_ARRAY;
  TypedArray(arrays_wide_t) w = EMPTY_TYPED_ARRAY;
  size_t i;
  int err = 0;

  TypedArrayEnsureRoom(a, 1);
  ST_FAIL_IF(err, TypedArrayRoom(a) < 1 || TypedArrayCapa(a) < 16);

  /* A request past the current capacity must be met, not landed short of. */
  TypedArrayAppend(a, "0123456789", 10);
  TypedArrayEnsureRoom(a, 1000);
  ST_FAIL_IF(err, TypedArrayRoom(a) < 1000 || TypedArraySize(a) != 10);
  ST_FAIL_IF(err, memcmp(TypedArrayElts(a), "0123456789", 10) != 0);

  /* Capacity must always keep capa*width representable. */
  TypedArrayEnsureRoom(w, 3);
  ST_FAIL_IF(err,
             TypedArrayRoom(w) < 3 ||
                 TypedArrayCapa(w) > ((size_t) -1) / sizeof(arrays_wide_t));

  /* Asking for the room left must not reach the allocator, which aborts on a
     borrowed store. That abort is the assertion (OSS-Fuzz 5622506602692608). */
  {
    char borrowed[64];
    TypedArray(char) b = EMPTY_TYPED_ARRAY;

    TypedArrayPtr(b) = borrowed;
    TypedArrayCapa(b) = sizeof(borrowed);
    TypedArraySize(b) = 10;
    TypedArrayEnsureRoom(b, TypedArrayRoom(b));
  } /* No TypedArrayFree: the store is not the allocator's. */

  /* A zero-count append on a never-grown array must not take the address of
     its missing store. Only Clang's UBSan can fail this case. */
  {
    TypedArray(char) z = EMPTY_TYPED_ARRAY;

    TypedArrayAppend(z, "abc", 0);
    TypedArrayFree(z);
  }

  /* Many small growths, checking the payload survives every reallocation. */
  for (i = 0; i < 5000; i++) {
    TypedArrayAdd(a, (char) ('a' + (i % 26)));
  }
  if (TypedArraySize(a) != 5010)
    err = 1;
  else {
    for (i = 0; i < 5000; i++) {
      ST_FAIL_IF(err, TypedArrayNth(a, 10 + i) != (char) ('a' + (i % 26)));
    }
  }

  TypedArrayFree(a);
  TypedArrayFree(w);
  return err;
}

/* Returns 0 when TypedArrayReserve, Push and At report what they did. */
static int array_push_selftests(void) {
  TypedArray(char) a = EMPTY_TYPED_ARRAY;
  void *ptr;
  size_t capa, size, i;
  int err = 0;

  /* A push at capacity grows the store and keeps what it held. */
  ST_FAIL_IF(err, !TypedArrayPush(a, 'a'));
  while (TypedArrayRoom(a) != 0)
    ST_FAIL_IF(err, !TypedArrayPush(a, (char) ('a' + TypedArraySize(a))));
  capa = TypedArrayCapa(a);
  ST_FAIL_IF(err, !TypedArrayPush(a, 'z'));
  ST_FAIL_IF(err, TypedArrayCapa(a) <= capa || TypedArraySize(a) != capa + 1);
  for (i = 1; i < capa; i++)
    ST_FAIL_IF(err, TypedArrayNth(a, i) != (char) ('a' + i));

  /* A room that fits exactly needs no grow. */
  ptr = TypedArrayPtr(a);
  capa = TypedArrayCapa(a);
  size = TypedArraySize(a);
  ST_FAIL_IF(err, TypedArrayRoom(a) == 0);
  /* Armed, so a realloc it should not make fails the reserve. */
  hts_realloct_fault_selftest = 1;
  ST_FAIL_IF(err, !TypedArrayReserve(a, TypedArrayRoom(a)));
  ST_FAIL_IF(err, hts_realloct_fault_selftest != 1);
  hts_realloct_fault_selftest = 0;
  ST_FAIL_IF(err, TypedArrayPtr(a) != ptr || TypedArrayCapa(a) != capa);

  /* A push after a refused grow still lands. */
  hts_realloct_fault_selftest = 1;
  ST_FAIL_IF(err, TypedArrayReserve(a, capa));
  hts_realloct_fault_selftest = 0;
  ST_FAIL_IF(err, TypedArrayPtr(a) != ptr || TypedArrayCapa(a) != capa ||
                      TypedArraySize(a) != size);
  ST_FAIL_IF(err, !TypedArrayPush(a, '!'));
  ST_FAIL_IF(err, TypedArraySize(a) != size + 1);

  /* At reads the element N names, and writes the last one. */
  ST_FAIL_IF(err, TypedArrayAt(a, 0) != 'a' || TypedArrayAt(a, 1) != 'b');
  ST_FAIL_IF(err, TypedArrayAt(a, TypedArraySize(a) - 1) != '!');
  TypedArrayAt(a, TypedArraySize(a) - 1) = '?';
  ST_FAIL_IF(err, TypedArrayNth(a, TypedArraySize(a) - 1) != '?');

  /* A push whose grow the allocator refuses fails and changes nothing. */
  while (TypedArrayRoom(a) != 0)
    ST_FAIL_IF(err, !TypedArrayPush(a, '.'));
  ptr = TypedArrayPtr(a);
  capa = TypedArrayCapa(a);
  hts_realloct_fault_selftest = 1;
  ST_FAIL_IF(err, TypedArrayPush(a, 'x'));
  hts_realloct_fault_selftest = 0;
  ST_FAIL_IF(err, TypedArrayPtr(a) != ptr || TypedArrayCapa(a) != capa ||
                      TypedArraySize(a) != capa);

  TypedArrayFree(a);
  return err;
}

/* Returns 0 when Room, HasRoom, Reserve, EnsureRoom, Append and Free evaluate
   their array argument once. */
static int array_single_eval_selftests(void) {
  typedef TypedArray(char) chars_t;
  chars_t a = EMPTY_TYPED_ARRAY;
  chars_t *const pa = &a;
  const char *src = "xyz";
  /* Counts the calls so far, so each check fails on a second use. */
  int evals = 0, err = 0;

  (void) TypedArrayRoom(*(evals++, pa));
  ST_FAIL_IF(err, evals != 1);
  (void) TypedArrayHasRoom(*(evals++, pa), 1);
  ST_FAIL_IF(err, evals != 2);
  ST_FAIL_IF(err, !TypedArrayReserve(*(evals++, pa), 4) || evals != 3);
  TypedArrayEnsureRoom(*(evals++, pa), 64);
  ST_FAIL_IF(err, evals != 4);
  TypedArrayAppend(*(evals++, pa), src, 3);
  ST_FAIL_IF(err, evals != 5);
  TypedArrayAppend(*(evals++, pa), src, 1);
  ST_FAIL_IF(err, evals != 6);
  TypedArrayAppend(a, (evals++, src), 2);
  ST_FAIL_IF(err, evals != 7);
  ST_FAIL_IF(err, TypedArraySize(a) != 6 ||
                      memcmp(TypedArrayElts(a), "xyzxxy", 6) != 0);
  TypedArrayFree(*(evals++, pa));
  ST_FAIL_IF(err, evals != 8);
  ST_FAIL_IF(err, TypedArrayPtr(a) != NULL || TypedArrayCapa(a) != 0);
  return err;
}

/* Returns 0 when a room past what a size_t holds fails at once and changes
   nothing. A missing bound loops forever, so the caller bounds the run. */
static int array_reserve_overflow_selftests(void) {
  TypedArray(char) a = EMPTY_TYPED_ARRAY;
  TypedArray(arrays_wide_t) w = EMPTY_TYPED_ARRAY;
  /* volatile keeps the overflowing rooms runtime values. */
  volatile size_t room;
  void *ptr;
  size_t capa;
  int err = 0;

  ST_FAIL_IF(err, !TypedArrayPush(a, 'k'));
  ptr = TypedArrayPtr(a);
  capa = TypedArrayCapa(a);
  room = (size_t) -1;
  ST_FAIL_IF(err, TypedArrayReserve(a, room));
  room = ((size_t) -1) / sizeof(arrays_wide_t) + 1;
  ST_FAIL_IF(err, TypedArrayReserve(w, room));
  ST_FAIL_IF(err, TypedArrayPtr(w) != NULL || TypedArrayCapa(w) != 0);
  ST_FAIL_IF(err, TypedArrayPtr(a) != ptr || TypedArrayCapa(a) != capa ||
                      TypedArraySize(a) != 1);
  ST_FAIL_IF(err, !TypedArrayPush(a, '!') || TypedArrayAt(a, 1) != '!');
  TypedArrayFree(a);
  return err;
}

/* The arena's promise is that what it hands out never moves, so this keeps
   every pointer it returns and re-reads them all at the end. */
static int st_arena(httrackp *opt, int argc, char **argv) {
  enum { count = 4096 };

  hts_arena arena = {NULL, 0, 0};
  char **kept = (char **) calloct(count, sizeof(*kept));
  char BIGSTK big[HTS_ARENA_MIN * 2];
  char token[256];
  int i;

  assertf(kept != NULL);

  /* Enough tokens to span many chunks, each holding its own index. */
  for (i = 0; i < count; i++) {
    snprintf(token, sizeof(token), "%d-%*s", i, 200, "x");
    kept[i] = hts_arena_strdup(&arena, token);
    assertf(kept[i] != NULL);
  }
  /* One allocation larger than a whole chunk takes one of its own. */
  memset(big, 'b', sizeof(big) - 1);
  big[sizeof(big) - 1] = '\0';
  assertf(hts_arena_strdup(&arena, big) != NULL);
  /* An aligned allocation is aligned whatever the byte-sized ones did to it. */
  for (i = 0; i < 8; i++) {
    void *const p = hts_arena_alloc(&arena, sizeof(hts_arena_align));

    assertf(p != NULL);
    assertf(((size_t) (char *) p) % HTS_ARENA_ALIGN == 0);
    assertf(hts_arena_strdup(&arena, "x") != NULL);
  }
  /* Nothing moved: every token still reads back as itself. */
  for (i = 0; i < count; i++) {
    snprintf(token, sizeof(token), "%d-%*s", i, 200, "x");
    assertf(strcmp(kept[i], token) == 0);
  }
  /* A size no allocation could hold is refused, not truncated. */
  assertf(hts_arena_alloc(&arena, (size_t) -1) == NULL);
  /* Strings are packed, because aligning each costs bytes on every link. */
  {
    hts_arena packed = {NULL, 0, 0};
    const char *const a = hts_arena_strdup(&packed, "abc");
    const char *const b = hts_arena_strdup(&packed, "de");

    assertf(a != NULL && b == a + sizeof("abc"));
    hts_arena_free(&packed);
  }

  freet(kept);
  hts_arena_free(&arena);
  assertf(arena.chunks == NULL && arena.size == 0 && arena.used == 0);
  hts_arena_free(&arena); /* releasing an empty arena is a no-op */
  printf("arena self-test OK\n");
  return 0;
}

/* Serialize 'count' UCS2 code units, re-encode them and compare the result
   against 'expect' (its length taken as the expected byte count, so a NUL is
   not usable inside a case). */
static int ucs2_check(const unsigned short *units, size_t count,
                      const char *expect, hts_boolean swap) {
  const size_t want = strlen(expect);
  unsigned char *src = (unsigned char *) malloct(count * 2 + 1);
  size_t got_size = (size_t) -1;
  char *got;
  size_t i;
  int err = 0;

  if (src == NULL)
    return 1;
  for (i = 0; i < count; i++) {
    src[i * 2 + (swap ? 0 : 1)] = (unsigned char) (units[i] & 0xff);
    src[i * 2 + (swap ? 1 : 0)] = (unsigned char) (units[i] >> 8);
  }
  got = hts_ucs2_to_utf8(hts_span_at((const char *) src, count * 2), swap,
                         &got_size);
  ST_FAIL_IF(err, got == NULL || got_size != want ||
                      memcmp(got, expect, want) != 0 || got[got_size] != '\0');
  freet(got);
  freet(src);
  return err;
}

/* Does replacing the NULs of in[0..len) give out, size and the byte past it
   kept? */
static int nul_replace_check(const char *in, size_t len, const char *out,
                             hts_boolean media_list) {
  htsblk r;
  int err = 0;

  memset(&r, 0, sizeof(r));
  r.adr = malloct(len + 1);
  if (r.adr == NULL)
    return 1;
  memcpy(r.adr, in, len);
  r.adr[len] = '\0'; /* the terminator, which must stay a NUL */
  r.size = (LLint) len;
  hts_blk_replace_nuls(&r, media_list);
  ST_FAIL_IF(err, r.size != (LLint) len || memcmp(r.adr, out, len) != 0 ||
                      r.adr[len] != '\0');
  freet(r.adr);
  return err;
}

static int st_nul_replace(httrackp *opt, int argc, char **argv) {
  int err = 0;
  htsblk empty;

  (void) opt;
  (void) argc;
  (void) argv;
  ST_FAIL_IF(err, nul_replace_check("a\0b", 3,
                                    "a\x7f"
                                    "b",
                                    HTS_FALSE));
  ST_FAIL_IF(err, nul_replace_check("\0=\0", 3, "\x7f=\x7f", HTS_FALSE));
  ST_FAIL_IF(err, nul_replace_check("a b", 3, "a b", HTS_FALSE));
  /* a .ram, .m3u or .aam entry is a link, so its NUL ends it */
  ST_FAIL_IF(err, nul_replace_check("a\0b\0", 4, "a b ", HTS_TRUE));
  memset(&empty, 0, sizeof(empty));
  hts_blk_replace_nuls(&empty, HTS_FALSE);
  ST_FAIL_IF(err, empty.adr != NULL || empty.size != 0);
  printf("nul-replace: %s\n", err ? "FAIL" : "OK");
  return err;
}

/* The growth is the UCS4 re-encoder's only allocation, so any return at all
   from a starved run says the refusal was not caught. */
static int st_ucs4_oom(httrackp *opt, int argc, char **argv) {
#if defined(__GNU__)
  /* GNU/Hurd kills a starved process with SIGSEGV before the tested abort. */
  printf("ucs4: a capped process does not survive here, skipped\n");
  return 0;
#elif !defined(_WIN32)
  {
    enum { units = 512 * 1024 };

    char *src = (char *) malloct(units);
    struct rlimit saved, tight;
    hts_UCS4 *out;

    if (src == NULL || getrlimit(RLIMIT_AS, &saved) != 0) {
      printf("ucs4: cannot cap memory, skipped\n");
      freet(src);
      return 0;
    }
    memset(src, 'a', units); /* one UCS4 unit per byte, so the output is 4x */
    tight = saved;
    tight.rlim_cur = 1024 * 1024;
    if (setrlimit(RLIMIT_AS, &tight) != 0) {
      printf("ucs4: cannot cap memory, skipped\n");
      freet(src);
      return 0;
    }
    out = hts_convertUTF8StringToUCS4(hts_span_at(src, units), NULL);
    (void) setrlimit(RLIMIT_AS, &saved);
    freet(src);
    if (out == NULL) {
      printf("ucs4: the refused growth returned instead of aborting\n");
      return 1;
    }
    freet(out);
    printf("ucs4: cap did not bite, skipped\n");
    return 0;
  }
#else
  printf("ucs4: cannot cap memory, skipped\n");
  return 0;
#endif
}

/* The bytes of array A, which may be unsigned char, as a span. */
#define BYTES_SPAN(A)                                                          \
  hts_span_at((const char *) (A), sizeof(A) + HTS_BUF_GUARD_(A))

static int st_ucs2(httrackp *opt, int argc, char **argv) {
  /* A BOM, ASCII, a two-byte and a three-byte code point, a surrogate pair
     and an unpaired surrogate: only the ASCII one is a single output byte. */
  static const unsigned short mixed[] = {0xFEFF, 'a',    0x00E9, 0x20AC,
                                         0xD83D, 0xDE00, 0xD800};
  static const char mixed_utf8[] = "\xEF\xBB\xBF"
                                   "a"
                                   "\xC3\xA9"
                                   "\xE2\x82\xAC"
                                   "\xF0\x9F\x98\x80"
                                   "\xEF\xBF\xBD";
  /* The ends of the supplementary range, planes 2 and 3, and halves out of
     order, doubled, or followed by a BMP unit. */
  static const unsigned short pairs[] = {
      0xD800, 0xDC00, 0xDBFF, 0xDFFF, 0xD840, 0xDC00, 0xD869, 0xDED6,
      0xD880, 0xDC3F, 0xDC00, 0xD800, 'b',    0xDC00, 0xDC00, 0xD800,
      0xD800, 0xD800, 0xDBFF, 0xD800, 0xE000, 0xDBFF};
  static const char pairs_utf8[] = "\xF0\x90\x80\x80"
                                   "\xF4\x8F\xBF\xBF"
                                   "\xF0\xA0\x80\x80"
                                   "\xF0\xAA\x9B\x96"
                                   "\xF0\xB0\x80\xBF"
                                   "\xEF\xBF\xBD"
                                   "\xEF\xBF\xBD"
                                   "b"
                                   "\xEF\xBF\xBD"
                                   "\xEF\xBF\xBD"
                                   "\xEF\xBF\xBD"
                                   "\xEF\xBF\xBD"
                                   "\xEF\xBF\xBD"
                                   "\xEF\xBF\xBD"
                                   "\xEF\xBF\xBD"
                                   "\xEE\x80\x80"
                                   "\xEF\xBF\xBD";
  /* A BOM, 'a', then one dangling byte: an odd-length (truncated) body. */
  static const unsigned char odd[] = {0xFF, 0xFE, 'a', 0, 'b'};
  static const unsigned short empty[] = {0};

  if (argc >= 1 && strcmp(argv[0], "oom") == 0) {
#ifndef _WIN32
    /* Starve the output allocation. Big enough that the allocator must ask
       the kernel rather than serve it from what it already holds. */
    enum { units = 512 * 1024 };

    unsigned char *src = (unsigned char *) malloct(units * 2);
    struct rlimit saved, tight;
    size_t out_size = 0;
    char *out;
    size_t i;

    if (src == NULL || getrlimit(RLIMIT_AS, &saved) != 0) {
      printf("ucs2: cannot cap memory, skipped\n");
      freet(src);
      return 0;
    }
    for (i = 0; i < units; i++) { /* U+20AC, three UTF-8 bytes each */
      src[i * 2] = 0x20;
      src[i * 2 + 1] = 0xAC;
    }
    tight = saved;
    tight.rlim_cur = 1024 * 1024;
    if (setrlimit(RLIMIT_AS, &tight) != 0) {
      printf("ucs2: cannot cap memory, skipped\n");
      freet(src);
      return 0;
    }
    out = hts_ucs2_to_utf8(hts_span_at((const char *) src, units * 2),
                           HTS_FALSE, &out_size);
    (void) setrlimit(RLIMIT_AS, &saved);
    freet(src);
    if (out != NULL) {
      /* RLIMIT_AS is advisory on this host, so the run cannot grade. */
      freet(out);
      printf("ucs2: cap did not bite, skipped\n");
      return 0;
    }
    printf("ucs2: oom OK\n");
    return 0;
#else
    printf("ucs2: cannot cap memory, skipped\n");
    return 0;
#endif
  } else {
    int err = 0;

    ST_FAIL_IF(err, ucs2_check(mixed, sizeof(mixed) / sizeof(mixed[0]),
                               mixed_utf8, HTS_TRUE));
    ST_FAIL_IF(err, ucs2_check(mixed, sizeof(mixed) / sizeof(mixed[0]),
                               mixed_utf8, HTS_FALSE));
    ST_FAIL_IF(err, ucs2_check(pairs, sizeof(pairs) / sizeof(pairs[0]),
                               pairs_utf8, HTS_TRUE));
    /* a pair that ends the body is still a pair */
    ST_FAIL_IF(err, ucs2_check(pairs, 2, "\xF0\x90\x80\x80", HTS_FALSE));
    {
      size_t n = 0;
      char *got = hts_ucs2_to_utf8(BYTES_SPAN(odd), HTS_TRUE, &n);

      ST_FAIL_IF(err, got == NULL || n != 7 ||
                          memcmp(got,
                                 "\xEF\xBB\xBF"
                                 "a"
                                 "\xEF\xBF\xBD",
                                 7) != 0);
      freet(got);
    }
    /* What the crawler converts on: some ASCII, almost nothing suspicious. */
    {
      static const unsigned char text[] = {'<', 0, 'p', 0, '>', 0, 0x2D, 0x4E,
                                           '<', 0, '/', 0, 'p', 0, '>',  0};
      static const unsigned char few[] = {'<', 0, 'p', 0, '>', 0, 0x2D, 0x4E};
      unsigned char bad[sizeof(text)];
      const hts_span odd_text =
          hts_span_at((const char *) text, sizeof(text) - 1);
      size_t k;

      ST_FAIL_IF(err, !hts_utf16_looks_like_text(BYTES_SPAN(text), HTS_TRUE) ||
                          hts_utf16_looks_like_text(BYTES_SPAN(few), HTS_TRUE));
      /* One unit each: lone high and low halves, private use, noncharacters
         and a C0 control; a dangling byte is not one of them. */
      for (k = 0; k < 6; k++) {
        static const unsigned short units[] = {0xD800, 0xDC00, 0xE000,
                                               0xF8FF, 0xFDD0, 0xFFFE};

        memcpy(bad, text, sizeof(text));
        bad[6] = (unsigned char) (units[k] & 0xff);
        bad[7] = (unsigned char) (units[k] >> 8);
        ST_FAIL_IF(err, hts_utf16_looks_like_text(BYTES_SPAN(bad), HTS_TRUE));
      }
      memcpy(bad, text, sizeof(text));
      bad[6] = 0x01;
      bad[7] = 0;
      ST_FAIL_IF(err, hts_utf16_looks_like_text(BYTES_SPAN(bad), HTS_TRUE) ||
                          !hts_utf16_looks_like_text(odd_text, HTS_TRUE));
    }
    /* 200 units allow 2 suspicious ones (1 in 200), not 3. */
    {
      unsigned char body[400];
      size_t k;

      for (k = 0; k < sizeof(body); k += 2) {
        body[k] = k < 6 ? 0x01 : 'a';
        body[k + 1] = 0;
      }
      ST_FAIL_IF(err, hts_utf16_looks_like_text(BYTES_SPAN(body), HTS_TRUE));
      body[0] = 'a';
      ST_FAIL_IF(err, !hts_utf16_looks_like_text(BYTES_SPAN(body), HTS_TRUE));
    }
    /* Every code unit alone, to pin the encoder against its ranges. */
    {
      unsigned int u;

      for (u = 0; u <= 0xFFFF && !err; u++) {
        const unsigned short unit = (unsigned short) u;
        char expect[4];
        size_t len = 0;

        if (u <= 0x7F)
          expect[len++] = (char) u;
        else if (u <= 0x7FF) {
          expect[len++] = (char) (0xC0 | (u >> 6));
          expect[len++] = (char) (0x80 | (u & 0x3F));
        } else if (u >= 0xD800 && u <= 0xDFFF) {
          expect[len++] = (char) 0xEF;
          expect[len++] = (char) 0xBF;
          expect[len++] = (char) 0xBD;
        } else {
          expect[len++] = (char) (0xE0 | (u >> 12));
          expect[len++] = (char) (0x80 | ((u >> 6) & 0x3F));
          expect[len++] = (char) (0x80 | (u & 0x3F));
        }
        expect[len] = '\0';
        ST_FAIL_IF(err, u != 0 && ucs2_check(&unit, 1, expect, HTS_TRUE));
      }
    }
    ST_FAIL_IF(err, ucs2_check(empty, 0, "", HTS_TRUE));
    printf("ucs2: %s\n", err ? "FAIL" : "OK");
    return err;
  }
}

static int st_arrays(httrackp *opt, int argc, char **argv) {
  /* volatile keeps the sizes below opaque, so these stay runtime checks rather
     than compile-time allocation warnings. */
  volatile size_t room;

  if (argc >= 1 && strcmp(argv[0], "overflow-capa") == 0) {
    /* Room whose byte size overflows a size_t must abort. */
    TypedArray(arrays_wide_t) w = EMPTY_TYPED_ARRAY;

    room = ((size_t) -1) / sizeof(arrays_wide_t) + 1;
    TypedArrayEnsureRoom(w, room);
    /* Printing the pointer keeps the compiler from folding this away. */
    printf("arrays: NOT aborted (%p)\n", TypedArrayPtr(w));
    return 1;
  } else if (argc >= 1 && strcmp(argv[0], "overflow-loop") == 0) {
    /* Doubling past SIZE_MAX must neither spin nor abort the process. */
    TypedArray(char) a = EMPTY_TYPED_ARRAY;
    int err = 0;

    TypedArrayAppend(a, "kept", 4);
    room = (size_t) -1 - TypedArraySize(a);
    TypedArrayEnsureRoom(a, room);
    ST_FAIL_IF(err, TypedArrayHasRoom(a, room));
    /* An append that cannot fit is a no-op, so existing bytes survive. */
    TypedArrayAppend(a, "lost", room);
    ST_FAIL_IF(err, TypedArraySize(a) != 4 ||
                        memcmp(TypedArrayElts(a), "kept", 4) != 0);
    printf("arrays: growth failure %s\n", err ? "FAIL" : "OK");
    TypedArrayFree(a);
    return err;
  } else if (argc >= 1 && strcmp(argv[0], "push") == 0) {
    const int err = array_push_selftests();

    printf("arrays: push %s\n", err ? "FAIL" : "OK");
    return err;
  } else if (argc >= 1 && strcmp(argv[0], "single-eval") == 0) {
    const int err = array_single_eval_selftests();

    printf("arrays: single eval %s\n", err ? "FAIL" : "OK");
    return err;
  } else if (argc >= 1 && strcmp(argv[0], "reserve-overflow") == 0) {
    const int err = array_reserve_overflow_selftests();

    printf("arrays: reserve overflow %s\n", err ? "FAIL" : "OK");
    return err;
  } else if (argc >= 1 && strcmp(argv[0], "at-past-end") == 0) {
    TypedArray(char) a = EMPTY_TYPED_ARRAY;

    room = 0;
    (void) TypedArrayPush(a, 'a');
    printf("arrays: NOT aborted (%d)\n", TypedArrayAt(a, room + 1));
    TypedArrayFree(a);
    return 1;
  } else {
    const int err = array_growth_selftests();

    printf("arrays: %s\n", err ? "FAIL" : "OK");
    return err;
  }
}

static int st_random(httrackp *opt, int argc, char **argv) {
  enum { want = 64, pad = 16, rounds = 8 };

  unsigned char buf[want + pad], first[want], touched[want], varies[want];
  int err = 0, live = 0, r, i;

  memset(touched, 0, sizeof(touched));
  memset(varies, 0, sizeof(varies));
  for (r = 0; r < rounds; r++) {
    /* A fixed canary cannot tell a skipped byte from one the fill wrote. */
    const unsigned char filler = (unsigned char) (0xa5 + r);

    memset(buf, filler, sizeof(buf));
    ST_FAIL_IF(err, !hts_random_bytes(buf, want));
    for (i = 0; i < want; i++) {
      if (buf[i] != filler)
        touched[i] = 1;
    }
    for (i = 0; i < pad; i++) {
      /* wrote past the requested length */
      ST_FAIL_IF(err, buf[want + i] != filler);
    }
    if (r == 0) {
      memcpy(first, buf, want);
    } else {
      for (i = 0; i < want; i++) {
        if (buf[i] != first[i])
          varies[i] = 1;
      }
    }
  }
  for (i = 0; i < want; i++) {
    /* a short fill left this byte alone in every round */
    ST_FAIL_IF(err, !touched[i]);
    live += varies[i];
  }
  /* A stuck or constant source cannot move half the bytes over 8 draws. */
  ST_FAIL_IF(err, live < want / 2);
  /* a zero-length ask succeeds and writes nothing */
  memset(buf, 0x5a, sizeof(buf));
  ST_FAIL_IF(err, !hts_random_bytes(buf, 0));
  for (i = 0; i < (int) sizeof(buf); i++) {
    ST_FAIL_IF(err, buf[i] != 0x5a);
  }
  {
    const hts_span raw = hts_span_at("\x00\x7f\x80\xff\xab", 5);
    char hex[2 * want + 4];

    memset(hex, 'X', sizeof(hex));
    ST_FAIL_IF(err, !hts_hex_encode(raw, hts_buf_at(hex, 11)) ||
                        strcmp(hex, "007f80ffab") != 0 || hex[11] != 'X');
    /* one byte short of the NUL */
    memset(hex, 'X', sizeof(hex));
    ST_FAIL_IF(err, hts_hex_encode(raw, hts_buf_at(hex, 10)) ||
                        hex[0] != '\0' || hex[1] != 'X');
    memset(hex, 'X', sizeof(hex));
    ST_FAIL_IF(err, hts_hex_encode(raw, hts_buf_at(hex, 0)) || hex[0] != 'X');
    memset(hex, 'X', sizeof(hex));
    ST_FAIL_IF(err, !hts_random_hex(hts_buf_at(hex, 2 * want + 1), want) ||
                        strspn(hex, "0123456789abcdef") != 2 * want ||
                        hex[2 * want] != '\0' || hex[2 * want + 1] != 'X');
    ST_FAIL_IF(err, hts_random_hex(hts_buf_at(hex, 2 * want), want) ||
                        hex[0] != '\0');
    memset(hex, 'X', sizeof(hex));
    ST_FAIL_IF(err, hts_random_hex(HTS_BUF(hex), want + 1) || hex[0] != '\0');
  }
  return st_verdict("random", err);
}

/* Does hts_abi_check() name exactly @p name with both sizes? */
static hts_boolean st_abi_names(const char *msg, const char *name,
                                size_t caller, size_t library) {
  char want[128];

  snprintf(want, sizeof(want),
           "%s is %lu bytes in this program but %lu in the library", name,
           (unsigned long) caller, (unsigned long) library);
  return msg != NULL && strcmp(msg, want) == 0;
}

/* Does hts_final_status_line() print want for st? */
static hts_boolean final_status_is(const hts_final_status *st,
                                   const char *want) {
  char line[512];

  hts_final_status_line(HTS_BUF(line), st);
  if (strcmp(line, want) == 0)
    return HTS_TRUE;
  fprintf(stderr, "final-status:\n got [%s]\nwant [%s]\n", line, want);
  return HTS_FALSE;
}

/* hts_final_status_line() against hand-written lines. */
static int st_final_status(httrackp *unused, int argc, char **argv) {
  static const hts_final_status base = {.duration = "3 seconds",
                                        .links = 5,
                                        .files = 3,
                                        .updated = -1,
                                        .written = 1000,
                                        .received = 999,
                                        .rate = 333,
                                        .ipfamily = "",
                                        .sandbox = ""};
  hts_final_status c = base;
  char line[512];
  int err = 0;

  (void) unused;
  (void) argc;
  (void) argv;
  err |= !final_status_is(&c, "mirror complete in 3 seconds: no errors; 5 "
                              "links scanned, 3 files written (1000 B), 999 "
                              "B received at 333 B/s");

  c = base;
  c.errors = c.warnings = c.messages = c.transport_failures = 1;
  c.updated = 0;
  err |= !final_status_is(
      &c, "mirror complete in 3 seconds: 1 error, 1 warning, 1 message, 1 "
          "link failed to transfer (mirror incomplete); 5 links scanned, 3 "
          "files written (1000 B), no files updated, 999 B received at 333 "
          "B/s");

  c = base;
  c.messages = 3;
  c.transport_failures = 2;
  c.updated = 7;
  err |= !final_status_is(
      &c, "mirror complete in 3 seconds: no errors, 3 messages, 2 links "
          "failed to transfer (mirror incomplete); 5 links scanned, 3 files "
          "written (1000 B), 7 files updated, 999 B received at 333 B/s");

  /* unit boundaries, rounded down */
  c = base;
  c.written = 1024;
  c.received = 1023;
  c.rate = 1048575;
  err |= !final_status_is(&c, "mirror complete in 3 seconds: no errors; 5 "
                              "links scanned, 3 files written (1.0 KiB), "
                              "1023 B received at 1023.9 KiB/s");
  c.written = 1048576;
  c.received = (int64_t) 5 << 40;
  c.rate = (int64_t) 1 << 60;
  err |= !final_status_is(&c, "mirror complete in 3 seconds: no errors; 5 "
                              "links scanned, 3 files written (1.0 MiB), 5.0 "
                              "TiB received at 1024.0 PiB/s");

  /* a ratio of 1.0 and a zero unpacked size print nothing */
  c = base;
  c.show_mptcp = HTS_TRUE;
  c.mptcp_fallbacks = 3;
  c.requests_x10 = 10;
  c.packed_bytes = 5;
  err |= !final_status_is(&c, "mirror complete in 3 seconds: no errors; 5 "
                              "links scanned, 3 files written (1000 B), 999 "
                              "B received at 333 B/s [MPTCP on 0 of 3 "
                              "connections]");

  c = base;
  c.requests_x10 = 11;
  c.sandbox = "seccomp";
  c.ipfamily = "IPv6 on 1 of 2 connections (50%)";
  err |= !final_status_is(&c, "mirror complete in 3 seconds: no errors; 5 "
                              "links scanned, 3 files written (1000 B), 999 "
                              "B received at 333 B/s [1.1 requests per "
                              "connection, IPv6 on 1 of 2 connections (50%), "
                              "confined by seccomp]");

  /* a compressed size far above the decompressed one is capped */
  c = base;
  c.packed_files = 1;
  c.packed_bytes = INT64_MAX;
  c.unpacked_bytes = 1;
  err |= !final_status_is(&c, "mirror complete in 3 seconds: no errors; 5 "
                              "links scanned, 3 files written (1000 B), 999 "
                              "B received at 333 B/s [1 file compressed to "
                              "9999%]");
  c.packed_bytes = (int64_t) 1 << 40;
  err |= !final_status_is(&c, "mirror complete in 3 seconds: no errors; 5 "
                              "links scanned, 3 files written (1000 B), 999 "
                              "B received at 333 B/s [1 file compressed to "
                              "9999%]");

  c = base;
  c.aborted = HTS_TRUE;
  c.errors = 2;
  c.warnings = 11;
  c.links = 19;
  c.files = 14;
  c.written = 412144;
  c.received = 145671;
  c.rate = 48557;
  c.packed_files = 13;
  c.packed_bytes = 118667; /* 29.9% */
  c.unpacked_bytes = 396880;
  c.requests_x10 = 42;
  c.ipfamily = "IPv6 only";
  c.show_mptcp = HTS_TRUE;
  c.mptcp_ok = 4;
  c.sandbox = "Landlock ABI 8";
  err |= !final_status_is(
      &c, "mirror aborted after 3 seconds: 2 errors, 11 warnings; 19 links "
          "scanned, 14 files written (402.4 KiB), 142.2 KiB received at 47.4 "
          "KiB/s [13 files compressed to 29%, 4.2 requests per connection, "
          "IPv6 only, MPTCP on 4 of 4 connections, confined by Landlock ABI "
          "8]");

  /* a short buffer clips and stays terminated */
  memset(line, 'Z', sizeof(line));
  hts_final_status_line(hts_buf_at(line, 20), &c);
  if (strcmp(line, "mirror aborted afte") != 0 || line[20] != 'Z') {
    fprintf(stderr, "final-status: clipped to [%s]\n", line);
    err = 1;
  }
  if (!err)
    printf("final-status: ok\n");
  return err;
}

static int st_abicheck(httrackp *unused, int argc, char **argv) {
  const size_t o = sizeof(httrackp), s = sizeof(hts_stat_struct),
               b = sizeof(lien_back), k = sizeof(htsblk);
  int err = 0;

  (void) unused;
  (void) argc;
  (void) argv;
  ST_FAIL_IF(err, HTS_ABI_CHECK() != NULL);
  /* an older front end sees shorter pointer-only structs */
  ST_FAIL_IF(err, hts_abi_check(o - 8, s, b, k - 8) != NULL);
  ST_FAIL_IF(
      err, !st_abi_names(hts_abi_check(o + 8, s, b, k), "httrackp", o + 8, o));
  ST_FAIL_IF(err, !st_abi_names(hts_abi_check(o, s + 8, b, k),
                                "hts_stat_struct", s + 8, s));
  ST_FAIL_IF(
      err, !st_abi_names(hts_abi_check(o, s, b + 8, k), "lien_back", b + 8, b));
  /* HTS_STAT and lien_back arrays need the exact size */
  ST_FAIL_IF(err, !st_abi_names(hts_abi_check(o, s - 8, b, k),
                                "hts_stat_struct", s - 8, s));
  ST_FAIL_IF(
      err, !st_abi_names(hts_abi_check(o, s, b - 8, k), "lien_back", b - 8, b));
  ST_FAIL_IF(err,
             !st_abi_names(hts_abi_check(o, s, b, k + 8), "htsblk", k + 8, k));
  ST_FAIL_IF(err, !st_abi_names(hts_abi_check(o + 8, s + 8, b + 8, k + 8),
                                "httrackp", o + 8, o));
  ST_FAIL_IF(err, !st_abi_names(hts_abi_check(o, s, b + 8, k + 8), "lien_back",
                                b + 8, b));
  return st_verdict("abicheck", err);
}

/* Build a path of exactly len chars under base; returns that length. */
static size_t st_structcheck_longpath(hts_buf dst, const char *base,
                                      size_t len) {
  size_t n = strlen(base);

  assertf(len < dst.size && n + 2 <= len);
  memmove(dst.p, base, n);
  while (n < len) {
    size_t seg = len - n - 1;

    if (seg > 200) /* stay under the usual 255-byte component limit */
      seg = len - n == 202 ? 199 : 200; /* never leave a bare separator */
    dst.p[n++] = '/';
    memset(dst.p + n, 'x', seg);
    n += seg;
  }
  dst.p[n] = '\0';
  return n;
}

/* The path guard, and the <name>~.txt rename structcheck() performs when a
   regular file sits where a directory has to go (#745). */
static int st_structcheck(httrackp *opt, int argc, char **argv) {
  char BIGSTK path[HTS_URLMAXSIZE * 2];
  char BIGSTK target[HTS_URLMAXSIZE * 2];
  FILE *fp;

  /* over the guard: refused before a single directory is created */
  st_structcheck_longpath(HTS_BUF(path), argv[0], HTS_URLMAXSIZE + 1);
  errno = 0;
  assertf(structcheck(path) == -1);
  assertf(errno == EINVAL);
  errno = 0;
  assertf(structcheck_utf8(path) == -1);
  assertf(errno == EINVAL);
  {
    char *const sep = strchr(path + strlen(argv[0]) + 1, '/');

    assertf(sep != NULL);
    sep[1] = '\0'; /* the outermost component it would have created */
    assertf(!dir_exists(path));
  }

  /* a bare file name creates nothing (run from a scratch directory) */
  assertf(structcheck("abc.zip") == 0);
  assertf(!dir_exists("a/"));
  assertf(structcheck_utf8("xyz.zip") == 0);
  assertf(!dir_exists("x/"));
  /* a relative path with no existing ancestor is created whole */
  assertf(structcheck_utf8("nx/a/b/c") == 0);
  assertf(dir_exists("nx/a/b/"));

  /* a regular file where a directory belongs is renamed to <name>~.txt */
  snprintf(path, sizeof(path), "%s/sc", argv[0]);
  fp = fopen(path, "wb");
  assertf(fp != NULL);
  fclose(fp);
  snprintf(path, sizeof(path), "%s/sc/sub/", argv[0]);
  assertf(structcheck(path) == 0);
  assertf(dir_exists(path));
  snprintf(target, sizeof(target), "%s/sc~.txt", argv[0]);
  assertf(fexist(target));
  /* "<name>.txt" is the save name of another URL, which would resume it */
  snprintf(target, sizeof(target), "%s/sc.txt", argv[0]);
  assertf(!fexist(target));

  /* the utf-8 entry point carries the same rename */
  snprintf(path, sizeof(path), "%s/u8", argv[0]);
  fp = FOPEN(path, "wb");
  assertf(fp != NULL);
  fclose(fp);
  snprintf(path, sizeof(path), "%s/u8/sub/", argv[0]);
  assertf(structcheck_utf8(path) == 0);
  assertf(dir_exists(path));
  snprintf(target, sizeof(target), "%s/u8~.txt", argv[0]);
  assertf(fexist_utf8(target));

  /* A deep path is created, and a file in its way is moved aside. */
  snprintf(path, sizeof(path), "%s/d1/d2/d3/d4/", argv[0]);
  assertf(structcheck_utf8(path) == 0);
  assertf(dir_exists(path));
  snprintf(path, sizeof(path), "%s/d1/f", argv[0]);
  fp = FOPEN(path, "wb");
  assertf(fp != NULL);
  fclose(fp);
  snprintf(path, sizeof(path), "%s/d1/f/x/y/z", argv[0]);
  assertf(structcheck_utf8(path) == 0);
  snprintf(path, sizeof(path), "%s/d1/f/x/y/", argv[0]);
  assertf(dir_exists(path));
  snprintf(target, sizeof(target), "%s/d1/f~.txt", argv[0]);
  assertf(fexist_utf8(target));

  /* an existing <name>~.txt is never replaced */
  for (int u8 = 0; u8 < 2; u8++) {
    const char *const nm = u8 ? "k8" : "kp";
    char got[16];

    snprintf(path, sizeof(path), "%s/%s~.txt", argv[0], nm);
    fp = FOPEN(path, "wb");
    assertf(fp != NULL);
    fputs("KEEP", fp);
    fclose(fp);
    snprintf(path, sizeof(path), "%s/%s~1.txt", argv[0], nm);
    fp = FOPEN(path, "wb");
    assertf(fp != NULL);
    fputs("TAKEN", fp);
    fclose(fp);
    snprintf(path, sizeof(path), "%s/%s", argv[0], nm);
    fp = FOPEN(path, "wb");
    assertf(fp != NULL);
    fputs("PAGE", fp);
    fclose(fp);
    snprintf(path, sizeof(path), "%s/%s/sub/", argv[0], nm);
    assertf((u8 ? structcheck_utf8(path) : structcheck(path)) == 0);
    assertf(dir_exists(path));
    snprintf(path, sizeof(path), "%s/%s~.txt", argv[0], nm);
    fp = FOPEN(path, "rb");
    assertf(fp != NULL);
    memset(got, 0, sizeof(got));
    assertf(fread(got, 1, 4, fp) == 4 && memcmp(got, "KEEP", 4) == 0);
    fclose(fp);
    snprintf(path, sizeof(path), "%s/%s~2.txt", argv[0], nm);
    fp = FOPEN(path, "rb");
    assertf(fp != NULL);
    assertf(fread(got, 1, 4, fp) == 4 && memcmp(got, "PAGE", 4) == 0);
    fclose(fp);
  }

  printf("structcheck self-test OK\n");
  return 0;
}

/* hts_gmtime() must not share gmtime()'s static buffer (#794). */
#define GMTIME_THREADS 8
#define GMTIME_ROUNDS 50000

static const struct {
  time_t t;
  int year, mon, mday, hour, min, sec, wday, yday;
} gmtime_refs[] = {
    {(time_t) 0, 70, 0, 1, 0, 0, 0, 4, 0},
    {(time_t) 951782400, 100, 1, 29, 0, 0, 0, 2, 59}, /* a leap day */
    {(time_t) 1000000000, 101, 8, 9, 1, 46, 40, 0, 251},
    {(time_t) 2147483647, 138, 0, 19, 3, 14, 7, 2, 18}, /* 32-bit ceiling */
};

#define GMTIME_REFS ((int) (sizeof(gmtime_refs) / sizeof(gmtime_refs[0])))

static hts_boolean gmtime_ref_matches(int i, const struct tm *tm) {
  if (tm->tm_year != gmtime_refs[i].year || tm->tm_mon != gmtime_refs[i].mon ||
      tm->tm_mday != gmtime_refs[i].mday ||
      tm->tm_hour != gmtime_refs[i].hour || tm->tm_min != gmtime_refs[i].min ||
      tm->tm_sec != gmtime_refs[i].sec || tm->tm_wday != gmtime_refs[i].wday ||
      tm->tm_yday != gmtime_refs[i].yday)
    return HTS_FALSE;
  return HTS_TRUE;
}

static htsmutex gmtime_lock = HTSMUTEX_INIT;
static int gmtime_bad = 0;

static void gmtime_thread(void *arg) {
  const int i = *(const int *) arg;
  int bad = 0, round;

  for (round = 0; round < GMTIME_ROUNDS; round++) {
    struct tm tmv;

    if (!hts_gmtime(gmtime_refs[i].t, &tmv) || !gmtime_ref_matches(i, &tmv))
      bad++;
  }
  hts_mutexlock(&gmtime_lock);
  gmtime_bad += bad;
  hts_mutexrelease(&gmtime_lock);
}

static int st_gmtime(httrackp *opt, int argc, char **argv) {
  static int idx[GMTIME_THREADS];
  int err = 0, i;

  for (i = 0; i < GMTIME_REFS; i++) {
    struct tm tmv;

    if (!hts_gmtime(gmtime_refs[i].t, &tmv)) {
      fprintf(stderr, "gmtime: conversion #%d failed\n", i);
      err = 1;
    } else if (!gmtime_ref_matches(i, &tmv)) {
      fprintf(stderr,
              "gmtime: #%d gave %04d-%02d-%02d %02d:%02d:%02d (wday %d, "
              "yday %d)\n",
              i, tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour,
              tmv.tm_min, tmv.tm_sec, tmv.tm_wday, tmv.tm_yday);
      err = 1;
    }
  }

  /* Callers detect failure only from the return value. */
  if (sizeof(time_t) >= 8) {
    const time_t beyond = (time_t) INT64_MAX;
    struct tm tmv;

    if (hts_gmtime(beyond, &tmv)) {
      fprintf(stderr,
              "gmtime: an out-of-range time_t was reported converted\n");
      err = 1;
    }
  }

  for (i = 0; i < GMTIME_THREADS; i++) {
    idx[i] = i % GMTIME_REFS;
    if (hts_newthread_checked(gmtime_thread, &idx[i]) != 0) {
      fprintf(stderr, "gmtime: cannot spawn\n");
      return 1;
    }
  }
  htsthread_wait();
  if (gmtime_bad != 0) {
    fprintf(stderr, "gmtime: %d/%d concurrent conversions were corrupt\n",
            gmtime_bad, GMTIME_THREADS * GMTIME_ROUNDS);
    err = 1;
  }

  return st_verdict("gmtime self-test", err);
}

/* Is the masked in exactly want? Prints the difference when it is not. */
static int maskpw_row(const char *in, const char *want, hts_mask_mode mode) {
  char *got = hts_mask_passwords(in, mode);
  const int err = got == NULL || strcmp(got, want) != 0;

  if (err)
    fprintf(stderr, "maskpw: '%.80s' gave '%.80s', want '%.80s'\n", in,
            got != NULL ? got : "(null)", want);
  freet(got);
  return err;
}

/* A hostile URL of n ":@" pairs: in a path it stays, in a userinfo it is one
   password. */
static int maskpw_pairs(size_t n) {
  const size_t len = 2 * n;
  char *pairs = (char *) malloct(len + 1);
  char *in = (char *) malloct(len + 32);
  int err;

  if (pairs == NULL || in == NULL) {
    freet(pairs);
    freet(in);
    return 1;
  }
  memset(pairs, ':', len);
  for (size_t i = 1; i < len; i += 2)
    pairs[i] = '@';
  pairs[len] = '\0';
  snprintf(in, len + 32, "http://h/x?%s", pairs);
  err = maskpw_row(in, in, HTS_MASK_LIST);
  snprintf(in, len + 32, "a%sh/ -x", pairs);
  err |= maskpw_row(in, "a:***@h/ -x", HTS_MASK_LIST);
  snprintf(in, len + 32, "http://a%sh", pairs);
  err |= maskpw_row(in, "http://a:***@h", HTS_MASK_ADDR);
  freet(pairs);
  freet(in);
  return err;
}

/* Do the nologin helpers hide the password and nothing else? */
static int nologin_rows(httrackp *opt) {
  static const struct {
    const char *in, *want;
  } adrs[] = {{"u:p@h:80", "u:***@h:80"},
              {"u:p@q@h", "u:***@h"},
              {"u@h", "***@h"},
              {":p@h", ":***@h"},
              {"h:80", "h:80"},
              {"file://", "file://"},
              {"https://h", "https://h"},
              {"https://u:p@h", "https://u:***@h"},
              {"https:Kq7:Zw9@h", "https:***@h"}},
    urls[] = {{"http://u:p@h/x", "http://u:***@h/x"},
              {"//u:p@q@h", "//u:***@h"},
              {"http://tok@h/x", "http://***@h/x"},
              {"HTTPS://u:a b@[::1]:8/", "HTTPS://u:***@[::1]:8/"},
              {"http://h/x?a@b", "http://h/x?a@b"},
              {"mailto:a@b", "mailto:a@b"},
              {"u:p@h/x", "u:p@h/x"},
              {"https:u:p@h/x", "https:u:***@h/x"},
              {"http:u@h", "http:***@h"},
              {"http://u:p@hostname.example/x", "http://u:***@hostname.e"},
              {"http://u:p@hostname.ex", "http://u:***@hostname.e"}};

  char buf[24];
  const int index = opt->state.concat.index;
  int err = 0;
  size_t i;

  for (i = 0; i < sizeof(adrs) / sizeof(adrs[0]); i++) {
    const char *got = adr_nologin_r(HTS_BUF(buf), adrs[i].in);

    if (strcmp(got, adrs[i].want) != 0) {
      fprintf(stderr, "adr_nologin: '%s' gave '%s'\n", adrs[i].in, got);
      err = 1;
    }
  }
  for (i = 0; i < sizeof(urls) / sizeof(urls[0]); i++) {
    const char *got = url_nologin_r(HTS_BUF(buf), urls[i].in);

    if (strcmp(got, urls[i].want) != 0) {
      fprintf(stderr, "url_nologin: '%s' gave '%s'\n", urls[i].in, got);
      err = 1;
    }
  }
  /* An address without a login is returned as is, and takes no buffer. */
  if (adr_nologin(opt, adrs[4].in) != adrs[4].in ||
      url_nologin(opt, urls[6].in) != urls[6].in ||
      opt->state.concat.index != index) {
    fprintf(stderr, "nologin: a rotating buffer was taken without a login\n");
    err = 1;
  }
  /* Without an opt, as back_delete(NULL, ...) logs, the login is dropped. */
  if (strcmp(adr_nologin(NULL, urls[0].in), "h/x") != 0 ||
      strcmp(url_nologin(NULL, urls[0].in), "h/x") != 0) {
    fprintf(stderr, "nologin: a NULL opt kept the login\n");
    err = 1;
  }
  if (strcmp(adr_nologin(opt, NULL), "") != 0) {
    fprintf(stderr, "nologin: a NULL address did not read as empty\n");
    err = 1;
  }
  return err;
}

/* Reads back the log of o, from offset at, into buf. */
static void secrets_read(FILE *fp, long at, hts_buf buf) {
  size_t n;

  fflush(fp);
  fseek(fp, at, SEEK_SET);
  n = fread(buf.p, 1, buf.size - 1, fp);
  buf.p[n] = '\0';
  fseek(fp, 0, SEEK_END);
}

/* Logs line through o and checks the log holds want, and none of bad. */
static int secrets_row(httrackp *o, FILE *fp, const char *line,
                       const char *want, const char *bad) {
  char got[4096];
  const long at = ftell(fp);

  hts_log_print(o, LOG_NOTICE, "%s", line);
  secrets_read(fp, at, HTS_BUF(got));
  if (strstr(got, want) == NULL || (bad != NULL && strstr(got, bad) != NULL)) {
    fprintf(stderr, "secrets: '%s' logged '%s', want '%s'\n", line, got, want);
    return 1;
  }
  return 0;
}

/* A hostile page offers 200 passwords, each twice: the first
   HTS_SECRET_MAX stay hidden, and one warning says so. */
static int secrets_full(void) {
  httrackp *const o = hts_create_opt();
  FILE *const fp = tmpfile();
  char got[4096];
  const char *w;
  int err = 0, i;

  if (o == NULL || fp == NULL) {
    fprintf(stderr, "secrets: out of memory\n");
    if (fp != NULL)
      fclose(fp);
    if (o != NULL)
      hts_free_opt(o);
    return 1;
  }
  o->log = fp;
  o->debug = LOG_DEBUG;
  for (i = 0; i < 200; i++) {
    char url[64];

    snprintf(url, sizeof(url), "http://u:ZPWCAP%03d@h/", i);
    hts_secret_add_login(o, url);
    hts_secret_add_login(o, url);
  }
  hts_log_print(o, LOG_NOTICE, "u:ZPWCAP000@h u:ZPWCAP%03d@h u:ZPWCAP%03d@h",
                HTS_SECRET_MAX - 1, HTS_SECRET_MAX);
  secrets_read(fp, 0, HTS_BUF(got));
  w = strstr(got, "passwords seen");
  if (strstr(got, "u:***@h u:***@h u:ZPWCAP064@h") == NULL || w == NULL ||
      strstr(w + 1, "passwords seen") != NULL) {
    fprintf(stderr, "secrets: full set logged '%s'\n", got);
    err = 1;
  }
  o->log = NULL;
  fclose(fp);
  hts_free_opt(o);
  return err;
}

/* Prints S with CR and LF spelt out. */
static void secretheaders_print(const char *s) {
  for (; *s != '\0'; s++)
    if (*s == '\r' || *s == '\n')
      printf("%s", *s == '\r' ? "\\r" : "\\n");
    else
      putchar(*s);
}

/* Prints, per argument, the tokens learnt, then the shown and logged forms. */
static int st_secretheaders(httrackp *opt, int argc, char **argv) {
  int a;

  (void) opt;
  for (a = 0; a < argc; a++) {
    httrackp *const o = hts_create_opt();
    FILE *const fp = tmpfile();
    char text[128], probe[128], got[1024];
    size_t n, i, j;

    if (o == NULL || fp == NULL) {
      fprintf(stderr, "secretheaders: out of memory\n");
      if (fp != NULL)
        fclose(fp);
      if (o != NULL)
        hts_free_opt(o);
      return 1;
    }
    if (st_decode_body(argv[a], HTS_BUF(text)) + 1 >= sizeof(text)) {
      fprintf(stderr, "secretheaders: input over %d bytes\n",
              (int) sizeof(text) - 2);
      fclose(fp);
      hts_free_opt(o);
      return 1;
    }
    n = strlen(text);
    hts_secret_add_headers(o, text);
    for (i = 0; i < n; i++)
      for (j = i + HTS_SECRET_TOKEN; j <= n; j++) {
        memcpy(probe, text + i, j - i);
        probe[j - i] = '\0';
        hts_hide_secrets(o, probe, sizeof(probe));
        if (strcmp(probe, "***") == 0)
          printf("[%.*s]", (int) (j - i), text + i);
      }
    printf(" shown=");
    secretheaders_print(hts_header_shown(o, text, HTS_BUF(got)));
    fprintfio(fp, text, "> ", o);
    secrets_read(fp, 0, HTS_BUF(got));
    printf(" log=");
    secretheaders_print(got);
    printf("\n");
    fclose(fp);
    hts_free_opt(o);
  }
  return 0;
}

/* Prints the slices of TEXT the log masks, its -%H log, and its shown form. */
static int st_secretslices(httrackp *opt, int argc, char **argv) {
  httrackp *const o = hts_create_opt();
  FILE *const fp = tmpfile();
  char headers[128], text[128], probe[128], got[1024];
  const size_t size = argc > 3 ? (size_t) atoi(argv[3]) : 0;
  size_t n, i, j;
  int err = 0;

  (void) opt;
  if (argc < 3 || o == NULL || fp == NULL || size > sizeof(got) ||
      st_decode_body(argv[1], HTS_BUF(headers)) + 1 >= sizeof(headers) ||
      st_decode_body(argv[2], HTS_BUF(text)) + 1 >= sizeof(text)) {
    fprintf(stderr, "secretslices: bad arguments\n");
    err = 1;
  } else {
    hts_secret_add_login(o, argv[0]);
    hts_secret_add_headers(o, headers);
    n = strlen(text);
    for (i = 0; i < n; i++)
      for (j = i + 1; j <= n; j++) {
        memcpy(probe, text + i, j - i);
        probe[j - i] = '\0';
        hts_hide_secrets(o, probe, sizeof(probe));
        if (strncmp(probe, text + i, j - i) != 0 || probe[j - i] != '\0') {
          printf("[%u,%u=", (unsigned) i, (unsigned) j);
          secretheaders_print(probe);
          printf("]");
        }
      }
    fprintfio(fp, text, "> ", o);
    secrets_read(fp, 0, HTS_BUF(got));
    printf(" log=");
    secretheaders_print(got);
    if (size != 0) {
      printf(" shown=");
      secretheaders_print(hts_header_shown(o, text, hts_buf_at(got, size)));
    }
    printf("\n");
  }
  if (fp != NULL)
    fclose(fp);
  if (o != NULL)
    hts_free_opt(o);
  return err;
}

/* The work of masking a line must grow linearly with it, even when every
   secret matches at every other byte and only the word start decides. Only the
   bytes before an '@', one in three here, may be compared with a secret. It
   sees only the reads the masker counts. */
static int secrets_cost(void) {
  httrackp *const o = hts_create_opt();
  char line[2048];
  size_t steps[2], budget = 0, secret_bytes = 0, k;
  int i, err = 0;

  if (o == NULL) {
    fprintf(stderr, "secrets: out of memory\n");
    return 1;
  }
  for (i = 0; i < 32; i++) {
    char url[256];
    int j;

    strcpybuff(url, "http://u:x");
    for (j = 0; j < i; j++)
      strcatbuff(url, "@:x");
    strcatbuff(url, "@h/");
    hts_secret_add_login(o, url);
    secret_bytes += 1 + 3 * (size_t) i;
  }
  for (k = 0; k < 2; k++) {
    const int reps = k == 0 ? 300 : 600;

    strcpybuff(line, "a/b?");
    for (i = 0; i < reps; i++)
      strcatbuff(line, ":x@");
    steps[k] = secret_mask_steps(o, hts_span_of(line));
    if (k == 0)
      budget = strlen(line) * (32 + 1 + secret_bytes / 2);
  }
  if (steps[0] == 0 || steps[0] > budget || steps[1] >= 3 * steps[0]) {
    fprintf(stderr, "secrets: masking cost %lu then %lu steps\n",
            (unsigned long) steps[0], (unsigned long) steps[1]);
    err = 1;
  }
  hts_free_opt(o);
  return err;
}

static int st_secrets(httrackp *opt, int argc, char **argv) {
  httrackp *const o = hts_create_opt();
  FILE *const fp = tmpfile();
  char got[4096];
  char big[HTS_SECRET_MAXLEN + 16];
  const char *w;
  long at;
  int err = 0;

  if (o == NULL || fp == NULL) {
    fprintf(stderr, "secrets: out of memory\n");
    if (fp != NULL)
      fclose(fp);
    if (o != NULL)
      hts_free_opt(o);
    return 1;
  }
  o->log = fp;
  o->debug = LOG_DEBUG;
  // none known: the line goes out as given
  err |= secrets_row(o, fp, "a u:index@h/index.html", "a u:index@h/index.html",
                     NULL);
  // a password is hidden only as a login, at any length
  hts_secret_add_login(o, "http://u:index@h/");
  hts_secret_add_login(o, "http://u:download@h/");
  err |= secrets_row(o, fp,
                     "a u:index@h/index.html http://index.example/ index@h "
                     "myindex@h /index (index@h <x:index@h \"index@h",
                     "a u:***@h/index.html http://index.example/ ***@h "
                     "myindex@h /index (***@h <x:***@h \"***@h",
                     NULL);
  err |= secrets_row(o, fp,
                     "GET /download/file.html ftp://download@h u:download@h",
                     "GET /download/file.html ftp://***@h u:***@h", NULL);
  // an address is no login
  err |= secrets_row(o, fp,
                     "mailto:index@h MAILTO:index@h news:index@h "
                     "a@index@h //x:index@h",
                     "mailto:index@h MAILTO:index@h news:index@h "
                     "a@index@h //x:index@h",
                     NULL);
  // a token is hidden anywhere, a short one not at all
  hts_secret_add_headers(o, "X-Keep: ZPWKEEP12345\r\n"
                            "Authorization: Bearer ZPWTOKEN123\r\n"
                            "cookie: a=1; sid=ZPWSID9999\r\n"
                            "Proxy-Authorization Basic ZPWNOCOLON1\r\n"
                            "Authorization: Bearer ZPWSHRT");
  err |= secrets_row(o, fp,
                     "GET /x?t=ZPWTOKEN123&s=ZPWSID9999 a=1 ZPWKEEP12345 "
                     "ZPWNOCOLON1 ZPWSHRT u:ZPWSHRT@h",
                     "GET /x?t=***&s=ZPWSID9999 a=1 ZPWKEEP12345 *** ZPWSHRT "
                     "u:ZPWSHRT@h",
                     NULL);
  // raw and unescaped, the way Basic sends it
  hts_secret_add_login(o, "ftp://u:ZPW%40ESC99@h/");
  err |= secrets_row(o, fp, "u:ZPW%40ESC99@h u:ZPW@ESC99@h ZPW%40ESC99",
                     "u:***@h u:***@h ZPW%40ESC99", NULL);
  // the user part of a login may hold an '@'
  hts_secret_add_login(o, "http://john@example.com:ZPWATPW99@h/");
  err |= secrets_row(o, fp, "http://john@example.com:ZPWATPW99@h/ ZPWATPW99",
                     "http://john@example.com:***@h/ ZPWATPW99", NULL);
  // a cookie value is no token: it is often an ordinary word
  hts_secret_add_headers(o, "Cookie: consent=zpwaccepted\r\n");
  err |=
      secrets_row(o, fp, "/privacy/zpwaccepted-terms.html consent=zpwaccepted",
                  "/privacy/zpwaccepted-terms.html consent=zpwaccepted", NULL);
  // a user alone is no password
  hts_secret_add_login(o, "http://ZPWUSERONLY@h/");
  err |= secrets_row(o, fp, "ZPWUSERONLY@h", "ZPWUSERONLY@h", NULL);
  // the unescaped login is learnt while the escaped one is under the cap
  {
    char url[sizeof(big) + 16], line[sizeof(big) + 16];
    size_t n;

    for (n = HTS_SECRET_MAXLEN - 1; n <= HTS_SECRET_MAXLEN; n++) {
      const hts_boolean fits = n < HTS_SECRET_MAXLEN;

      memset(big, fits ? 'F' : 'G', n);
      memcpy(big, "%41", 3);
      big[n] = '\0';
      snprintf(url, sizeof(url), "http://u:%s@h/", big);
      hts_secret_add_login(o, url);
      snprintf(line, sizeof(line), "u:A%s@h", big + 3);
      err |= secrets_row(o, fp, line, fits ? "u:***@h" : line,
                         fits ? NULL : "***");
    }
  }
  // too long to keep: one warning
  memset(big, 'Z', sizeof(big) - 1);
  big[sizeof(big) - 1] = '\0';
  at = ftell(fp);
  hts_secret_add(o, hts_span_at(big, HTS_SECRET_MAXLEN + 1), HTS_SECRET_HEADER);
  hts_secret_add(o, hts_span_at(big + 1, HTS_SECRET_MAXLEN + 1),
                 HTS_SECRET_LOGIN);
  secrets_read(fp, at, HTS_BUF(got));
  w = strstr(got, "over 1024 bytes");
  if (w == NULL || strstr(w + 1, "over 1024 bytes") != NULL) {
    fprintf(stderr, "secrets: a long secret logged '%s'\n", got);
    err = 1;
  }
  err |= secrets_row(o, fp, big, big, "***");
  // the -%H log and a front end's own buffer
  at = ftell(fp);
  fprintfio(fp, "GET /?k=ZPWTOKEN123 HTTP/1.1\r\nX-K: ZPWTOKEN123\r\n", "<<< ",
            o);
  secrets_read(fp, at, HTS_BUF(got));
  if (strcmp(got, "<<< GET /?k=*** HTTP/1.1\r\n<<< X-K: ***\r\n") != 0) {
    fprintf(stderr, "secrets: fprintfio wrote '%s'\n", got);
    err = 1;
  }
  strcpybuff(got, "h/x?t=ZPWTOKEN123");
  hts_hide_secrets(o, got, sizeof(got));
  if (strcmp(got, "h/x?t=***") != 0) {
    fprintf(stderr, "secrets: hts_hide_secrets gave '%s'\n", got);
    err = 1;
  }
  o->log = NULL;
  fclose(fp);
  hts_free_opt(o);
  err |= secrets_full();
  err |= secrets_cost();
  return st_verdict("secrets self-test", err);
}

static int st_maskpw(httrackp *opt, int argc, char **argv) {
  static const struct {
    hts_mask_mode mode;
    const char *in, *want;
  } rows[] = {
      {HTS_MASK_LIST, "", ""},
      {HTS_MASK_LIST, "u:p@h http://v:q@g +*:*@* -*:*@*/x",
       "u:***@h http://v:***@g +*:*@* -*:*@*/x"},
      {HTS_MASK_LIST, "HTTP://u:p@h:80/x ftp://u:p@h",
       "HTTP://u:***@h:80/x ftp://u:***@h"},
      {HTS_MASK_LIST, "http://h1/ http://h/?r=ftp://u:p@g/",
       "http://h1/ http://h/?r=ftp://u:p@g/"},
      {HTS_MASK_LIST, "http://h/x?t=10:30@x", "http://h/x?t=10:30@x"},
      {HTS_MASK_ADDR, "http://u:p@h/", "http://u:***@h/"},
      {HTS_MASK_ADDR, "http://u@h/", "http://***@h/"},
      {HTS_MASK_ADDR, "http://:p@h/", "http://:***@h/"},
      {HTS_MASK_ADDR, "http://u:@h/", "http://u:***@h/"},
      // the engine splits the userinfo at the last '@'
      {HTS_MASK_ADDR, "http://u:p@SECRETB@h/", "http://u:***@h/"},
      {HTS_MASK_ADDR, "http://user:pw;SECRETA@h/", "http://user:***@h/"},
      {HTS_MASK_ADDR, "http://u:a,b=c\"d'e(f)<g> h@h/", "http://u:***@h/"},
      {HTS_MASK_ADDR, "http://u:a%2Fb@h/", "http://u:***@h/"},
      // a raw '/' ends the authority, so the engine sends no password
      {HTS_MASK_ADDR, "http://u:a/b@h/", "http://u:a/b@h/"},
      {HTS_MASK_ADDR, "u:p@h:8080", "u:***@h:8080"},
      {HTS_MASK_ADDR, "u:p@q@h:8080", "u:***@h:8080"},
      {HTS_MASK_ADDR, "u:a b@h/", "u:***@h/"},
      {HTS_MASK_ADDR, "http://u:p@h:8080", "http://u:***@h:8080"},
      {HTS_MASK_ADDR, "h:8080", "h:8080"},
      {HTS_MASK_ADDR, "u@h:8080", "***@h:8080"},
      {HTS_MASK_LIST, "tok@h/ http://tok@g/ +*@g/*",
       "***@h/ http://***@g/ +*@g/*"},
  };

  static const char *const modes[] = {"list", "addr"};
  int err = 0;
  size_t i;

  if (argc >= 2) {
    char *got = NULL;

    for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++)
      if (strcmp(argv[0], modes[i]) == 0)
        got = hts_mask_passwords(argv[1], (hts_mask_mode) i);
    if (got == NULL)
      return 1;
    printf("%s\n", got);
    freet(got);
    return 0;
  }
  for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++)
    err |= maskpw_row(rows[i].in, rows[i].want, rows[i].mode);
  err |= nologin_rows(opt);
  err |= maskpw_pairs(300);
  err |= maskpw_pairs(10000);
  return st_verdict("maskpw self-test", err);
}

/* #806: hts_localtime() must own its output too, same rationale as
   hts_gmtime() (#794). Reference table computed under TZ=XXX5 (fixed
   UTC-5, no DST), which the driving .test script sets. */
#define LOCALTIME_THREADS 8
#define LOCALTIME_ROUNDS 50000

static const struct {
  time_t t;
  int year, mon, mday, hour, min, sec, wday, yday;
} localtime_refs[] = {
    {(time_t) 0, 69, 11, 31, 19, 0, 0, 3, 364},
    {(time_t) 951782400, 100, 1, 28, 19, 0, 0, 1,
     58}, /* a leap day, GMT side */
    {(time_t) 1000000000, 101, 8, 8, 20, 46, 40, 6, 250},
    {(time_t) 2147483647, 138, 0, 18, 22, 14, 7, 1, 17},
};

#define LOCALTIME_REFS                                                         \
  ((int) (sizeof(localtime_refs) / sizeof(localtime_refs[0])))

static hts_boolean localtime_ref_matches(int i, const struct tm *tm) {
  if (tm->tm_year != localtime_refs[i].year ||
      tm->tm_mon != localtime_refs[i].mon ||
      tm->tm_mday != localtime_refs[i].mday ||
      tm->tm_hour != localtime_refs[i].hour ||
      tm->tm_min != localtime_refs[i].min ||
      tm->tm_sec != localtime_refs[i].sec ||
      tm->tm_wday != localtime_refs[i].wday ||
      tm->tm_yday != localtime_refs[i].yday)
    return HTS_FALSE;
  return HTS_TRUE;
}

static htsmutex localtime_lock = HTSMUTEX_INIT;
static int localtime_bad = 0;

static void localtime_thread(void *arg) {
  const int i = *(const int *) arg;
  int bad = 0, round;

  for (round = 0; round < LOCALTIME_ROUNDS; round++) {
    struct tm tmv;

    if (!hts_localtime(localtime_refs[i].t, &tmv) ||
        !localtime_ref_matches(i, &tmv))
      bad++;
  }
  hts_mutexlock(&localtime_lock);
  localtime_bad += bad;
  hts_mutexrelease(&localtime_lock);
}

static int st_localtime(httrackp *opt, int argc, char **argv) {
  static int idx[LOCALTIME_THREADS];
  int err = 0, i;

  for (i = 0; i < LOCALTIME_REFS; i++) {
    struct tm tmv;

    if (!hts_localtime(localtime_refs[i].t, &tmv)) {
      fprintf(stderr, "localtime: conversion #%d failed\n", i);
      err = 1;
    } else if (!localtime_ref_matches(i, &tmv)) {
      fprintf(stderr,
              "localtime: #%d gave %04d-%02d-%02d %02d:%02d:%02d (wday %d, "
              "yday %d)\n",
              i, tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour,
              tmv.tm_min, tmv.tm_sec, tmv.tm_wday, tmv.tm_yday);
      err = 1;
    }
  }

  if (sizeof(time_t) >= 8) {
    const time_t beyond = (time_t) INT64_MAX;
    struct tm tmv;

    if (hts_localtime(beyond, &tmv)) {
      fprintf(stderr,
              "localtime: an out-of-range time_t was reported converted\n");
      err = 1;
    }
  }

  for (i = 0; i < LOCALTIME_THREADS; i++) {
    idx[i] = i % LOCALTIME_REFS;
    if (hts_newthread_checked(localtime_thread, &idx[i]) != 0) {
      fprintf(stderr, "localtime: cannot spawn\n");
      return 1;
    }
  }
  htsthread_wait();
  if (localtime_bad != 0) {
    fprintf(stderr, "localtime: %d/%d concurrent conversions were corrupt\n",
            localtime_bad, LOCALTIME_THREADS * LOCALTIME_ROUNDS);
    err = 1;
  }

  /* get_filetime_rfc822() must report GMT, never the process's local zone,
     and never a silent fallback to it on gmtime() failure (#806). */
  {
    char path[HTS_URLMAXSIZE];
    char date[256];
    struct tm parsed;

    snprintf(path, sizeof(path), "%s/filetime.bin", argv[0]);
    structcheck(path);
    {
      FILE *fp = FOPEN(path, "wb");

      if (fp == NULL) {
        fprintf(stderr, "localtime: cannot write %s\n", path);
        return 1;
      }
      fputc('x', fp);
      fclose(fp);
    }
    if (set_filetime_rfc822(path, "Tue, 29 Feb 2000 00:00:00 GMT") != 0) {
      fprintf(stderr, "localtime: cannot set %s's mtime\n", path);
      err = 1;
    } else if (!get_filetime_rfc822(path, HTS_BUF(date))) {
      fprintf(stderr, "localtime: get_filetime_rfc822 failed on %s\n", path);
      err = 1;
    } else if (convert_time_rfc822(&parsed, date) == NULL ||
               parsed.tm_year != 100 || parsed.tm_mon != 1 ||
               parsed.tm_mday != 29 || parsed.tm_hour != 0) {
      fprintf(stderr,
              "localtime: get_filetime_rfc822 reported \"%s\" (TZ=%s)\n", date,
              getenv("TZ") ? getenv("TZ") : "");
      err = 1;
    }
  }

  return st_verdict("localtime self-test", err);
}

/* Dates on both sides of 2038-01-19T03:14:07Z, where a 32-bit time_t ends.
   argv[0] is a scratch directory for the file-time check. The clip rows only
   bite on a 32-bit time_t, which CI's linux-i386 job runs. */
static int st_y2038(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *date;
    int64_t secs;
  } cases[] = {
      {"Thu, 01 Jan 1970 00:00:00 GMT", 0},
      {"Wed, 31 Dec 1969 23:59:59 GMT", -1},
      {"Fri, 13 Dec 1901 20:45:52 GMT", -2147483648LL},
      {"Tue, 29 Feb 2000 12:00:00 GMT", 951825600},
      {"Tue, 19 Jan 2038 03:14:07 GMT", 2147483647},
      {"Tue, 19 Jan 2038 03:14:08 GMT", 2147483648LL},
      {"Sun, 07 Feb 2106 06:28:15 GMT", 4294967295LL},
      {"Sun, 07 Feb 2106 06:28:16 GMT", 4294967296LL},
      {"Fri, 31 Dec 9999 23:59:59 GMT", 253402300799LL},
      /* centuries that are not leap years */
      {"Thu, 01 Mar 1900 00:00:00 GMT", -2203891200LL},
      {"Mon, 01 Mar 2100 00:00:00 GMT", 4107542400LL},
  };

  const time_t ref = (time_t) 2147483640; /* 2038-01-19T03:14:00Z */
  const hts_boolean narrow = sizeof(time_t) < sizeof(int64_t);
  size_t i;
  int err = 0;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const int64_t got = hts_parse_date(cases[i].date, 50);

    if (got != cases[i].secs) {
      printf("y2038: \"%s\" gave " LLintP ", expected " LLintP "\n",
             cases[i].date, (LLint) got, (LLint) cases[i].secs);
      err = 1;
    }
  }

  /* Out-of-range fields carry over as timegm() does. */
  {
    struct tm tm;

    memset(&tm, 0, sizeof(tm));
    tm.tm_year = 138;
    tm.tm_mon = 12; /* January 2039 */
    tm.tm_mday = 0; /* the day before: 2038-12-31 */
    tm.tm_hour = -1;
    if (hts_utc_seconds(&tm) != 2177362800LL) {
      printf("y2038: unnormalised fields gave " LLintP "\n",
             (LLint) hts_utc_seconds(&tm));
      err = 1;
    }
    tm.tm_year = 138;
    tm.tm_mon = -23; /* February 2036 */
    tm.tm_mday = 1;
    tm.tm_hour = 0;
    if (hts_utc_seconds(&tm) != 2085436800LL) {
      printf("y2038: a negative month gave " LLintP "\n",
             (LLint) hts_utc_seconds(&tm));
      err = 1;
    }
    /* years 0 and -1, below the first 400-year era */
    tm.tm_year = -1900;
    tm.tm_mon = 0;
    if (hts_utc_seconds(&tm) != -62167219200LL) {
      printf("y2038: year 0 gave " LLintP "\n", (LLint) hts_utc_seconds(&tm));
      err = 1;
    }
    tm.tm_year = -1901;
    if (hts_utc_seconds(&tm) != -62198755200LL) {
      printf("y2038: year -1 gave " LLintP "\n", (LLint) hts_utc_seconds(&tm));
      err = 1;
    }
  }

  /* A wait across the 2038 boundary, and one too long for an int. */
  if (hts_parse_retry_after("Tue, 19 Jan 2038 03:14:00 GMT", ref) != 0 ||
      hts_parse_retry_after("Tue, 19 Jan 2038 03:14:10 GMT", ref) != 10 ||
      hts_parse_retry_after("Sat, 19 Jan 2039 03:14:00 GMT", ref) !=
          365 * 86400 ||
      hts_parse_retry_after("Sun, 07 Feb 2106 06:28:16 GMT", ref) != INT_MAX ||
      hts_parse_retry_after("Fri, 31 Dec 9999 23:59:59 GMT", ref) != INT_MAX) {
    printf("y2038: a Retry-After date past 2038 was misread\n");
    err = 1;
  }

  /* A date past time_t clips and never wraps. */
  if ((int64_t) hts_time_clip(2147483648LL) !=
          (narrow ? 2147483647LL : 2147483648LL) ||
      (int64_t) hts_time_clip(253402300799LL) !=
          (narrow ? 2147483647LL : 253402300799LL) ||
      (int64_t) hts_time_clip(-2147483649LL) !=
          (narrow ? -2147483648LL : -2147483649LL) ||
      (int64_t) hts_time_clip(2147483647LL) != 2147483647LL) {
    printf("y2038: hts_time_clip wrapped\n");
    err = 1;
  }
  {
    time_t got = (time_t) 7;

    if (hts_time_exact(2147483648LL, &got) != !narrow ||
        (int64_t) got != (narrow ? 7 : 2147483648LL) ||
        !hts_time_exact(2147483647LL, &got) || (int64_t) got != 2147483647LL ||
        hts_time_exact(-2147483649LL, &got) != !narrow) {
      printf("y2038: hts_time_exact accepted a clipped date\n");
      err = 1;
    }
  }

  /* A mirrored file dated after 2038 keeps that date, or the last second a
     32-bit time_t holds. */
  if (argc >= 1) {
    char path[HTS_URLMAXSIZE];
    FILE *fp;
    hts_boolean wide_fs = HTS_TRUE;

    snprintf(path, sizeof(path), "%s/y2038.bin", argv[0]);
    structcheck(path);
    fp = FOPEN(path, "wb");
    if (fp == NULL) {
      printf("y2038: cannot write %s\n", path);
      return 1;
    }
    fclose(fp);
#ifndef _WIN32
    /* XFS without bigtime and ext4 with 128-byte inodes clip past 2038. Raw
       calls, so a clipping get_filetime() cannot switch its own check off. */
    if (!narrow) {
      struct utimbuf tim;
      struct stat st;

      tim.actime = tim.modtime = (time_t) cases[6].secs;
      (void) utime(path, &tim);
      if (stat(path, &st) != 0 || (int64_t) st.st_mtime != cases[6].secs) {
        printf("y2038: this filesystem clips dates past 2038, skipped\n");
        wide_fs = HTS_FALSE;
      }
    }
#endif
    for (i = 5; wide_fs && i <= 6; i++) {
      const int64_t want = narrow ? 2147483647LL : cases[i].secs;
      time_t got;

      if (set_filetime_rfc822(path, cases[i].date) != 0) {
        printf("y2038: cannot date %s as \"%s\"\n", path, cases[i].date);
        err = 1;
      } else if ((int64_t) (got = get_filetime(path)) != want) {
        printf("y2038: \"%s\" dated the file " LLintP ", expected " LLintP "\n",
               cases[i].date, (LLint) got, (LLint) want);
        err = 1;
      }
    }
    /* The epoch and -1 mean no date: refused, and the file keeps its time. */
    if (set_filetime_rfc822(path, cases[4].date) != 0 ||
        set_filetime_rfc822(path, cases[0].date) != -1 ||
        set_filetime_rfc822(path, cases[1].date) != -1 ||
        (int64_t) get_filetime(path) != cases[4].secs) {
      printf("y2038: the epoch changed the file's date\n");
      err = 1;
    }
  }

  return st_verdict("y2038", err);
}

/* Poison the whole arena, then copy str to its offset off. */
static void repoison(hts_buf arena, size_t off, const char *str) {
  memset(arena.p, '#', arena.size);
  strlcpybuff(arena.p + off, str, arena.size - off);
}

/* The x[strlen(x) - 1] class is tested here (#770, #781, #821). The byte
   below the string holds '#' because a stray NUL would look untouched. */
static int st_lastchar(httrackp *opt, int argc, char **argv) {
  enum { off = 8 };

  char arena[16];
  char *const s = &arena[off];
  const int guard = off - 1; /* what the old idiom clobbers */
  int err = 0;

  /* the empty string: every helper must report "nothing" and touch nothing */
  repoison(HTS_BUF(arena), off, "");
  ST_CHECK(err, hts_lastchar(s) == '\0');
  ST_CHECK(err, arena[guard] == '#');
  repoison(HTS_BUF(arena), off, "");
  ST_CHECK(err, hts_striplastchar(s, '/') == HTS_FALSE);
  ST_CHECK(err, arena[guard] == '#');
  ST_CHECK(err, s[0] == '\0');
  repoison(HTS_BUF(arena), off, "");
  ST_CHECK(err, hts_choplastchar(s) == HTS_FALSE);
  ST_CHECK(err, arena[guard] == '#');
  ST_CHECK(err, s[0] == '\0');

  /* a '/' at the underflow spot must not pass for the last byte (#768) */
  repoison(HTS_BUF(arena), off, "");
  arena[guard] = '/';
  ST_CHECK(err, hts_lastchar(s) == '\0');
  ST_CHECK(err, hts_striplastchar(s, '/') == HTS_FALSE);
  ST_CHECK(err, arena[guard] == '/');

  /* non-empty: ordinary behaviour */
  repoison(HTS_BUF(arena), off, "ab/");
  ST_CHECK(err, hts_lastchar(s) == '/');
  ST_CHECK(err, hts_striplastchar(s, '/') == HTS_TRUE);
  ST_CHECK(err, strcmp(s, "ab") == 0);
  ST_CHECK(err, hts_striplastchar(s, '/') == HTS_FALSE);
  ST_CHECK(err, strcmp(s, "ab") == 0);
  ST_CHECK(err, hts_choplastchar(s) == HTS_TRUE);
  ST_CHECK(err, strcmp(s, "a") == 0);
  ST_CHECK(err, hts_choplastchar(s) == HTS_TRUE);
  ST_CHECK(err, s[0] == '\0');
  ST_CHECK(err, arena[guard] == '#');

  /* one-character string: the boundary the guards get wrong */
  repoison(HTS_BUF(arena), off, "/");
  ST_CHECK(err, hts_lastchar(s) == '/');
  ST_CHECK(err, hts_striplastchar(s, '/') == HTS_TRUE);
  ST_CHECK(err, s[0] == '\0');
  ST_CHECK(err, arena[guard] == '#');

  /* the pointer spelling (#781): on an empty string the address must be the
     terminating NUL, never the byte before it */
  repoison(HTS_BUF(arena), off, "");
  ST_CHECK(err, hts_lastcharoffset(s) == 0);
  ST_CHECK(err, hts_lastcharptr(s) == s);
  ST_CHECK(err, *hts_lastcharptr(s) == '\0');
  *hts_lastcharptr(s) = 'Z'; /* a write through it must stay inside s */
  ST_CHECK(err, arena[guard] == '#');
  ST_CHECK(err, s[0] == 'Z');

  /* the neighbour must not be mistaken for the string's own last byte */
  repoison(HTS_BUF(arena), off, "");
  arena[guard] = '/';
  ST_CHECK(err, hts_lastcharptr(s) == s);
  ST_CHECK(err, *hts_lastcharptr(s) != '/');
  ST_CHECK(err, arena[guard] == '/');

  /* the walk-back loops the sites use must stop at once on an empty string */
  repoison(HTS_BUF(arena), off, "");
  {
    const char *p = hts_lastcharptr(s);
    int steps = 0;

    while (p > s && *p != '/')
      p--, steps++;
    ST_CHECK(err, steps == 0);
    ST_CHECK(err, p == s);
  }

  repoison(HTS_BUF(arena), off, "ab/");
  ST_CHECK(err, hts_lastcharoffset(s) == 2);
  ST_CHECK(err, hts_lastcharptr(s) == s + 2);
  ST_CHECK(err, *hts_lastcharptr(s) == '/');
  repoison(HTS_BUF(arena), off, "/");
  ST_CHECK(err, hts_lastcharptr(s) == s);
  ST_CHECK(err, *hts_lastcharptr(s) == '/');
  ST_CHECK(err, arena[guard] == '#');

  /* the size_t index spelling (#821): (i > 0) cannot reject SIZE_MAX, so only
     a safe seed stops the sites' walk-back */
  repoison(HTS_BUF(arena), off, "");
  {
    const size_t vacuous = strlen(s) - 1;
    size_t i = hts_lastcharoffset(s);
    int steps = 0;

    ST_CHECK(err, vacuous > 0);
    ST_CHECK(err, i == 0);
    /* step-capped so a bad seed fails the count instead of running off */
    while ((i > 0) && (steps < 8) && (s[i] != '/'))
      i--, steps++;
    ST_CHECK(err, steps == 0);
    ST_CHECK(err, s[i] != '/');
    ST_CHECK(err, arena[guard] == '#');
  }

  /* and the same loop must still find the real byte on a non-empty string */
  repoison(HTS_BUF(arena), off, "a/b");
  {
    size_t i = hts_lastcharoffset(s);
    int steps = 0;

    while ((i > 0) && (steps < 8) && (s[i] != '/'))
      i--, steps++;
    ST_CHECK(err, i == 1);
    ST_CHECK(err, arena[guard] == '#');
  }

  /* control: the canary must catch the unguarded idiom's write */
  repoison(HTS_BUF(arena), off, "");
  s[-1] = '\0';
  ST_CHECK(err, arena[guard] != '#');
  repoison(HTS_BUF(arena), off, "");
  *(s + strlen(s) - 1) = 'X';
  ST_CHECK(err, arena[guard] != '#');

  return st_verdict("lastchar self-test", err);
}

/* The character classes htslib.h defines, paired with the htssafe.h set string
   a strspn()/strcspn() skip names them by. A macro cannot be a table entry, so
   each gets a wrapper. */
static hts_boolean cc_space(unsigned char c) { return is_space((char) c) != 0; }

static hts_boolean cc_realspace(unsigned char c) {
  return is_realspace((char) c) != 0;
}

static hts_boolean cc_taborspace(unsigned char c) {
  return is_taborspace((char) c) != 0;
}

static hts_boolean cc_retorsep(unsigned char c) {
  return is_retorsep((char) c) != 0;
}

static const struct {
  const char *set;
  hts_boolean (*pred)(unsigned char);
} cc_classes[] = {
    {HTS_SPACES, cc_space},
    {HTS_REALSPACES, cc_realspace},
    {HTS_TABORSPACES, cc_taborspace},
    {HTS_RETORSEP, cc_retorsep},
};

/* Do strspn() and strcspn() over class CLS land where the loops they replaced
   would have landed in S? */
static hts_boolean cc_span_agrees(size_t cls, const char *s) {
  const char *const set = cc_classes[cls].set;
  hts_boolean (*const pred)(unsigned char) = cc_classes[cls].pred;
  size_t span, cspan;

  /* the span loop needs no terminator guard, because no class holds byte 0 */
  for (span = 0; pred((unsigned char) s[span]) != 0; span++)
    ;
  for (cspan = 0; s[cspan] != '\0' && pred((unsigned char) s[cspan]) == 0;
       cspan++)
    ;
  return strspn(s, set) == span && strcspn(s, set) == cspan;
}

/* -#test=chartab: HTS_BLANKS holds exactly SPACE, TAB, CR and LF, and lochar()
   lowercases ASCII letters only, for every byte. */
static int st_chartab(httrackp *opt, int argc, char **argv) {
  int err = 0;
  int c;

  for (c = 1; c < 256; c++) {
    const hts_boolean blank = c == 32 || c == 9 || c == 13 || c == 10;
    const char ch = (char) c;

    if ((strchr(HTS_BLANKS, ch) != NULL) != blank) {
      printf("HTS_BLANKS: byte %d is %s\n", c, blank ? "missing" : "present");
      err = 1;
    }
  }
  for (c = 0; c < 256; c++) {
    const char ch = (char) c;
    const char want = (char) (c >= 65 && c <= 90 ? c + 32 : c);

    if (lochar(ch) != want) {
      printf("lochar: byte %d gives %d, want %d\n", c, (int) lochar(ch),
             (int) want);
      err = 1;
    }
  }
  return st_verdict("chartab", err);
}

/* -#test=strcasecmp: hts_strcasecmp folds A-Z and compares unsigned bytes. */
static int st_strcasecmp(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *a, *b;
    int sign;
  } cases[] = {
      {"ab", "abc", -1},
      {"", "about.html", -1},
      {"a.com", "a.com.evil", -1},
      {"", "TRUE", -1},
      {"abd", "abc", 1},
      {"ABC", "abc", 0},
      {"", "", 0},
      {"TRUE", "true", 0},
      {"A_b", "ab", -1},
      {"\xc3\xa9t\xc3\xa9", "zoo", 1},
  };

  size_t i;
  int err = 0;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const int ab = hts_strcasecmp(cases[i].a, cases[i].b);
    const int ba = hts_strcasecmp(cases[i].b, cases[i].a);
    const int sign = (ab > 0) - (ab < 0);

    if (sign != cases[i].sign || (ba > 0) - (ba < 0) != -sign) {
      printf("strcasecmp: (\"%s\", \"%s\") gives %d, reversed %d\n", cases[i].a,
             cases[i].b, ab, ba);
      err = 1;
    }
  }
  return st_verdict("strcasecmp", err);
}

static void uninit_worker_noop(void *arg) { (void) arg; }

/* Did the worker's hts_uninit() return with the thread lock still built? */
static hts_boolean uninit_worker_kept;

static void uninit_worker(void *arg) {
  (void) arg;
  hts_uninit();
  uninit_worker_kept = htsthread_lock_live();
}

static void uninit_report(const char *step) {
  printf("%s:psl-%s,lock-%s", step, hts_psl_loaded() ? "on" : "off",
         htsthread_lock_live() ? "on" : "off");
}

/* A worker's hts_uninit() must neither wait for itself nor free the lock it
   still takes. Then two hts_uninit() calls free the Public Suffix List and the
   thread lock, and hts_init() plus a new worker rebuild both. */
static int st_uninit(httrackp *opt, int argc, char **argv) {
  int i;

  hts_init();
  if (hts_newthread_checked(uninit_worker, NULL) != 0)
    return 1;
  htsthread_wait();
  printf("worker:%s", uninit_worker_kept ? "kept" : "freed");
  hts_init();
  for (i = 0; i < 2; i++) {
    hts_uninit();
    uninit_report(" uninit");
  }
  hts_init();
  if (hts_newthread_checked(uninit_worker_noop, NULL) != 0)
    return 1;
  htsthread_wait();
  uninit_report(" rejoin");
  printf("\n");
  return 0;
}

/* The byte below the string holds '#' because a stray NUL looks untouched. */
static int st_rtrim(httrackp *opt, int argc, char **argv) {
  enum { off = 8 };

  char arena[24];
  char *const s = &arena[off];
  const int guard = off - 1;
  int err = 0;
  int c;
  size_t cls;

  /* nothing but spaces: the case that ran the old loop off the front */
  repoison(HTS_BUF(arena), off, "   ");
  hts_rtrim(s, HTS_REALSPACES);
  ST_CHECK(err, s[0] == '\0');
  ST_CHECK(err, arena[guard] == '#');

  /* a space below the string must not be trimmed as part of it */
  repoison(HTS_BUF(arena), off, "   ");
  arena[guard] = ' ';
  hts_rtrim(s, HTS_REALSPACES);
  ST_CHECK(err, s[0] == '\0');
  ST_CHECK(err, arena[guard] == ' ');

  repoison(HTS_BUF(arena), off, "");
  hts_rtrim(s, HTS_REALSPACES);
  ST_CHECK(err, s[0] == '\0');
  ST_CHECK(err, arena[guard] == '#');

  repoison(HTS_BUF(arena), off, "a b \t\r\n");
  hts_rtrim(s, HTS_REALSPACES);
  ST_CHECK(err, strcmp(s, "a b") == 0);
  ST_CHECK(err, arena[guard] == '#');

  repoison(HTS_BUF(arena), off, "ab");
  hts_rtrim(s, HTS_REALSPACES);
  ST_CHECK(err, strcmp(s, "ab") == 0);

  /* quotes count as space for is_space() but not for is_realspace() */
  repoison(HTS_BUF(arena), off, "v\" ");
  hts_rtrim(s, HTS_REALSPACES);
  ST_CHECK(err, strcmp(s, "v\"") == 0);
  repoison(HTS_BUF(arena), off, "v\" ");
  hts_rtrim(s, HTS_SPACES);
  ST_CHECK(err, strcmp(s, "v") == 0);

  /* Each set string must hold exactly the bytes its macro accepts, or a
     strspn()/strcspn() skip stops somewhere the old loop did not. */
  for (cls = 0; cls < sizeof(cc_classes) / sizeof(cc_classes[0]); cls++) {
    for (c = 0; c < 256; c++) {
      const char b = (char) c;
      /* strchr() answers yes for the terminator, so byte 0 (member of no
         class) is spelled out. */
      const hts_boolean in_set =
          c != 0 && strchr(cc_classes[cls].set, b) != NULL;

      ST_CHECK(err, in_set == cc_classes[cls].pred((unsigned char) c));
    }
  }

  /* A skip lands where its loop did. Three letters cover shorter strings
     because the terminator is one, and the first takes every byte value. */
  for (cls = 0; cls < sizeof(cc_classes) / sizeof(cc_classes[0]); cls++) {
    /* 'x' is in no class, so the alphabet always holds a non-member */
    ST_CHECK(err, !cc_classes[cls].pred((unsigned char) 'x'));
    for (c = 1; c < 256; c++) {
      const char alpha[3] = {(char) c, 'x', '\0'};
      int i, j, k;

      for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) {
          for (k = 0; k < 3; k++) {
            const char word[4] = {alpha[i], alpha[j], alpha[k], '\0'};

            ST_CHECK(err, cc_span_agrees(cls, word));
          }
        }
      }
    }
  }

  /* control: the canary must be able to fail */
  repoison(HTS_BUF(arena), off, "   ");
  s[-1] = '\0';
  ST_CHECK(err, arena[guard] != '#');

  return st_verdict("rtrim self-test", err);
}

/* Format EXPECTED into S as two arguments, and check what came back. HEAD and
   TAIL are scratch buffers. */
static int strsprintf_case(String *s, hts_span expected, hts_buf head,
                           hts_buf tail) {
  const size_t len = expected.len, half = len / 2;

  assertf(len < head.size && len < tail.size);
  memcpy(head.p, expected.p, half);
  head.p[half] = '\0';
  memcpy(tail.p, expected.p + half, len - half);
  tail.p[len - half] = '\0';
  StringSprintf(*s, "%s%s", head.p, tail.p);
  return StringLength(*s) == len && StringCapacity(*s) > len &&
         memcmp(StringBuff(*s), expected.p, len) == 0 &&
         StringBuff(*s)[len] == '\0';
}

/* Copy PREFIX bytes of EXPECTED into S, then StringCatPrintf the rest. */
static int strcatprintf_case(String *s, hts_span expected, size_t prefix) {
  const hts_span rest = hts_span_skip(expected, prefix);
  const size_t len = expected.len;

  StringMemcpy(*s, expected.p, prefix);
  StringCatPrintf(*s, "%.*s", (int) rest.len, rest.p);
  return StringLength(*s) == len && StringCapacity(*s) > len &&
         memcmp(StringBuff(*s), expected.p, len) == 0 &&
         StringBuff(*s)[len] == '\0';
}

/* An output as long as the capacity (256, doubling) must fit its NUL (#836). */
static int st_strsprintf(httrackp *opt, int argc, char **argv) {
  static const size_t caps[] = {256, 512, 1024, 2048};

  enum { maxLen = 2100 };

  char *expected = malloct(maxLen + 1);
  char *head = malloct(maxLen + 1);
  char *tail = malloct(maxLen + 1);
  const hts_buf hbuf = hts_buf_at(head, maxLen + 1);
  const hts_buf tbuf = hts_buf_at(tail, maxLen + 1);
  String reused = STRING_EMPTY;
  size_t i, len;
  int err = 0;

  if (expected == NULL || head == NULL || tail == NULL) {
    printf("strsprintf self-test: FAIL (out of memory)\n");
    freet(expected);
    freet(head);
    freet(tail);
    return 1;
  }
  for (i = 0; i < maxLen; i++)
    expected[i] = (char) ('a' + (i % 26));
  expected[maxLen] = '\0';

  /* a total of 0 still allocates, so StringBuff is never NULL after it */
  {
    String s = STRING_EMPTY;

    StringRoomTotal(s, 0);
    if (StringBuff(s) == NULL) {
      printf("  FAIL: StringRoomTotal(0) left no buffer\n");
      err = 1;
    }
    StringFree(s);
  }

  /* one call on a String whose capacity is pinned to the boundary, so len ==
     capacity is reached exactly once per boundary */
  for (i = 0; !err && i < sizeof(caps) / sizeof(caps[0]); i++) {
    for (len = caps[i] - 3; !err && len <= caps[i] + 3; len++) {
      String s = STRING_EMPTY;

      StringRoomTotal(s, caps[i]);
      if (StringCapacity(s) != caps[i]) {
        printf("  FAIL: capacity %u pinned to %u\n", (unsigned) caps[i],
               (unsigned) StringCapacity(s));
        err = 1;
      } else if (!strsprintf_case(&s, hts_span_at(expected, len), hbuf, tbuf)) {
        printf("  FAIL: length %u at capacity %u\n", (unsigned) len,
               (unsigned) caps[i]);
        err = 1;
      }
      StringFree(s);
    }
  }

  /* the same String reused: its capacity grows under it between calls, and a
     shorter output must not leave the previous one behind */
  for (len = 0; !err && len <= maxLen; len++) {
    if (!strsprintf_case(&reused, hts_span_at(expected, len), hbuf, tbuf)) {
      printf("  FAIL: growing length %u\n", (unsigned) len);
      err = 1;
    }
  }
  for (len = maxLen + 1; !err && len-- > 0;) {
    if (!strsprintf_case(&reused, hts_span_at(expected, len), hbuf, tbuf)) {
      printf("  FAIL: shrinking length %u\n", (unsigned) len);
      err = 1;
    }
  }
  StringFree(reused);

  /* StringCatPrintf past a prefix, with the total landing on each boundary */
  for (i = 0; !err && i < sizeof(caps) / sizeof(caps[0]); i++) {
    static const size_t prefixes[] = {0, 1, 100};
    size_t k;

    for (k = 0; !err && k < sizeof(prefixes) / sizeof(prefixes[0]); k++) {
      for (len = caps[i] - 3; !err && len <= caps[i] + 3; len++) {
        String s = STRING_EMPTY;

        StringRoomTotal(s, caps[i]);
        if (!strcatprintf_case(&s, hts_span_at(expected, len), prefixes[k])) {
          printf("  FAIL: appended length %u past %u at capacity %u\n",
                 (unsigned) len, (unsigned) prefixes[k], (unsigned) caps[i]);
          err = 1;
        }
        StringFree(s);
      }
    }
  }

  {
    String s = STRING_EMPTY; /* buffer still NULL */

    StringCatPrintf(s, "%s", "abc");
    if (StringBuff(s) == NULL || strcmp(StringBuff(s), "abc") != 0 ||
        StringLength(s) != 3) {
      printf("  FAIL: append to a never-written String\n");
      err = 1;
    }
    StringFree(s);
  }

  /* An argument libc cannot convert empties the String. Probe libc first,
     because some platforms format an unpaired surrogate. */
  {
    static const wchar_t bad[] = {(wchar_t) 0xd800, 0};
    char probe[32];

    if (snprintf(probe, sizeof(probe), "%ls", bad) < 0) {
      String s = STRING_EMPTY;

      StringCopy(s, "leftover");
      StringSprintf(s, "%ls", bad);
      if (StringNotEmpty(s) || StringBuff(s) == NULL ||
          StringBuff(s)[0] != '\0') {
        printf("  FAIL: a failed conversion left %u bytes behind\n",
               (unsigned) StringLength(s));
        err = 1;
      }
      /* StringCatPrintf keeps what was there before */
      StringCopy(s, "leftover");
      StringCatPrintf(s, "x%ls", bad);
      if (strcmp(StringBuff(s), "leftover") != 0 ||
          StringLength(s) != strlen("leftover")) {
        printf("  FAIL: a failed append left %u bytes\n",
               (unsigned) StringLength(s));
        err = 1;
      }
      StringFree(s);
    } else { /* stderr: test 150 pins stdout to the one-line verdict */
      fprintf(stderr, "  (skipped: this libc formats an unconvertible wide "
                      "string)\n");
    }
  }

  /* WebDAV pops a trailing '/', so a give-up that empties the String must
     not underflow its length. */
  {
    String never = STRING_EMPTY;
    String cleared = STRING_EMPTY;

    StringPopRight(never); /* never written to: buffer_ is still NULL */
    if (StringLength(never) != 0 || StringBuff(never) != NULL) {
      printf("  FAIL: pop on an unallocated String\n");
      err = 1;
    }
    StringClear(cleared);
    StringPopRight(cleared);
    if (StringLength(cleared) != 0 || StringBuff(cleared)[0] != '\0') {
      printf("  FAIL: pop on an emptied String\n");
      err = 1;
    }
    /* control: the guard must not swallow a pop that has a byte to drop */
    StringSprintf(cleared, "ab");
    StringPopRight(cleared);
    if (StringLength(cleared) != 1 || strcmp(StringBuff(cleared), "a") != 0) {
      printf("  FAIL: pop on a non-empty String\n");
      err = 1;
    }
    StringFree(never);
    StringFree(cleared);
  }

  freet(expected);
  freet(head);
  freet(tail);

  return st_verdict("strsprintf self-test", err);
}

#ifndef _WIN32
/* Point both output streams at fd, raise code, and hand back the errno the
   handler left behind, or 0 if it put the caller's back. */
static int sig_raise_on(int code, int fd) {
  static const int sentinel = 0x5167;
  int saved_out, saved_err, leaked;

  fflush(stdout);
  fflush(stderr);
  saved_out = dup(1);
  saved_err = dup(2);
  assertf(saved_out != -1 && saved_err != -1);
  assertf(dup2(fd, 1) != -1 && dup2(fd, 2) != -1);
  errno = sentinel;
  assertf(raise(code) == 0);
  leaked = errno;
  assertf(dup2(saved_out, 1) != -1 && dup2(saved_err, 2) != -1);
  close(saved_out);
  close(saved_err);
  return leaked == sentinel ? 0 : leaked;
}

/* httrack.c's own handlers, reached here because main() installs them before
   any self-test runs. */
static int st_sighandlers(httrackp *opt, int argc, char **argv) {
  static const struct {
    int code;
    const char *name;
    const char *says; /* what the user must still be told, NULL if silent */
    hts_boolean with_code; /* the line ends with the signal number and a ')' */
    int stop_before;       /* the stop level a SIGINT finds, and leaves */
    int stop_after;
  } cases[] = {
      {SIGCHLD, "SIGCHLD", NULL, HTS_FALSE, 0, 0},
      {SIGPIPE, "SIGPIPE", NULL, HTS_FALSE, 0, 0},
      {SIGTERM, "SIGTERM", "Exit requested to engine (signal ", HTS_TRUE, 0, 0},
      {SIGHUP, "SIGHUP", "Exit requested to engine (signal ", HTS_TRUE, 0, 0},
      {SIGINT, "SIGINT",
       "** Finishing pending transfers.. press ^C again to cut them.",
       HTS_FALSE, 0, HTS_STOP_FINISH},
      /* a cap's stop is not the user's first */
      {SIGINT, "SIGINT after a cap",
       "** Finishing pending transfers.. press ^C again to cut them.",
       HTS_FALSE, HTS_STOP_ENGINE, HTS_STOP_FINISH},
      {SIGINT, "a second SIGINT",
       "** Cutting transfers.. press ^C again to quit.", HTS_FALSE,
       HTS_STOP_FINISH, HTS_STOP_CUT}};

  /* a descriptor no write can succeed on, so a leaked errno shows */
  const int readonly = open("/dev/null", O_RDONLY);
  FILE *const capture = tmpfile();
  int capfd;
  int err = 0;
  size_t i;

  assertf(readonly != -1);
  assertf(capture != NULL);
  capfd = fileno(capture);
  assertf(capfd != -1);

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const int code = cases[i].code;
    int pass;

    /* Twice: on the refusing descriptor, where a leaked errno shows, and on a
       file, where what the handler wrote can be read back. */
    for (pass = 0; pass < 2; pass++) {
      const int fd = pass == 0 ? readonly : capfd;
      char captured[512];
      ssize_t got;
      void (*installed)(int);
      int leaked;

      /* the control: a disposition main() never touched proves nothing below */
      installed = signal(code, SIG_DFL);
      assertf(installed != SIG_ERR);
      assertf(signal(code, installed) == SIG_DFL);
      /* under nohup, main() keeps SIGHUP ignored on purpose */
      if (code == SIGHUP && installed == SIG_IGN) {
        printf("  SKIP: SIGHUP is ignored on entry\n");
        break;
      }
      if (installed == SIG_DFL || installed == SIG_IGN) {
        printf("  FAIL: %s carries no handler to exercise\n", cases[i].name);
        err = 1;
        break;
      }
      /* sig_leave() only takes its own branch during a mirror; outside one it
         ends the process, which is what the third ^C is for */
      if (code == SIGINT)
        opt->state._hts_in_mirror = 1;
      opt->state.stop = cases[i].stop_before;
      /* the handler writes at the shared offset, so rewind as well as empty */
      assertf(ftruncate(capfd, 0) == 0);
      assertf(lseek(capfd, 0, SEEK_SET) == 0);

      leaked = sig_raise_on(code, fd);
      if (leaked != 0) {
        printf("  FAIL: the %s handler left errno at %d\n", cases[i].name,
               leaked);
        err = 1;
      }
      /* and it still did its job */
      if ((code == SIGTERM || code == SIGHUP) && opt->state.exit_xh != 1) {
        printf("  FAIL: %s did not ask the engine to exit\n", cases[i].name);
        err = 1;
      }
      if (code == SIGINT && opt->state.stop != cases[i].stop_after) {
        printf("  FAIL: %s left the stop level at %d, not %d\n", cases[i].name,
               opt->state.stop, cases[i].stop_after);
        err = 1;
      }
      opt->state._hts_in_mirror = 0;
      opt->state.exit_xh = 0;
      opt->state.stop = 0;
      /* sig_finish() and sig_leave() re-arm to the terminating handler, so the
         next raise would end the process instead of testing it */
      assertf(signal(code, installed) != SIG_ERR);

      if (pass == 0)
        continue;
      assertf(lseek(capfd, 0, SEEK_SET) == 0);
      got = read(capfd, captured, sizeof(captured) - 1);
      assertf(got >= 0);
      captured[got] = '\0';
      if (cases[i].says == NULL) {
        if (got != 0) {
          printf("  FAIL: %s is meant to be silent, but wrote \"%s\"\n",
                 cases[i].name, captured);
          err = 1;
        }
      } else {
        char want[256];

        if (cases[i].with_code)
          snprintf(want, sizeof(want), "%s%d)", cases[i].says, code);
        else
          snprintf(want, sizeof(want), "%s", cases[i].says);
        if (strstr(captured, want) == NULL) {
          printf("  FAIL: %s wrote \"%s\" instead of \"%s\"\n", cases[i].name,
                 captured, want);
          err = 1;
        }
      }
    }
  }
  close(readonly);
  fclose(capture);
  return st_verdict("sighandlers self-test", err);
}
#endif

#ifndef _WIN32
/* Raised by the child's atexit hook below. */
static int sigterm_atexit_fd = -1;

static void sigterm_atexit_marker(void) {
  const char c = 'A';

  (void) (write(sigterm_atexit_fd, &c, 1) == 1);
}

/* The ^C that terminates must skip atexit, where OpenSSL's teardown can
   deadlock on the malloc lock the interrupted thread holds. */
static int st_sigterm(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *name;
    int in_mirror; /* sig_leave() only defers while a mirror runs */
    int sig;
    int raises;
  } cases[] = {{"a ^C outside a mirror", 0, SIGINT, 1},
               {"the third ^C during a mirror", 1, SIGINT, 3},
               {"the second SIGTERM during a mirror", 1, SIGTERM, 2}};

  int err = 0;
  size_t i;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    FILE *const errs = tmpfile();
    char marker[8], said[512];
    int fds[2], status = -1;
    ssize_t got;
    pid_t pid;

    assertf(errs != NULL);
    assertf(pipe(fds) == 0);
    fflush(NULL); /* nothing buffered for the child to flush or to drop */
    pid = fork();
    assertf(pid != -1);
    if (pid == 0) {
      int n;

      close(fds[0]);
      sigterm_atexit_fd = fds[1];
      /* an unarmed hook would make every exit() look like _exit() */
      if (atexit(sigterm_atexit_marker) != 0)
        _exit(71);
      if (dup2(fileno(errs), 2) == -1)
        _exit(72);
      opt->state._hts_in_mirror = cases[i].in_mirror;
      for (n = 0; n < cases[i].raises; n++) {
        if (raise(cases[i].sig) != 0)
          _exit(73);
      }
      _exit(74); /* the handler returned, so it terminated nothing */
    }
    close(fds[1]);
    got = read(fds[0], marker, sizeof(marker));
    assertf(got >= 0);
    close(fds[0]);
    assertf(waitpid(pid, &status, 0) == pid);

    if (!WIFEXITED(status)) {
      /* SIG_DFL would land here, and then the case below proves nothing */
      printf("  FAIL: %s killed the child by signal %d instead of exiting\n",
             cases[i].name, WIFSIGNALED(status) ? WTERMSIG(status) : -1);
      err = 1;
    } else if (WEXITSTATUS(status) != 128 + cases[i].sig) {
      printf("  FAIL: %s left the child at exit code %d, not %d\n",
             cases[i].name, WEXITSTATUS(status), 128 + cases[i].sig);
      err = 1;
    } else if (got != 0) {
      printf("  FAIL: %s ran the atexit chain\n", cases[i].name);
      err = 1;
    }
    /* and the user is still told, so safety was not bought with silence */
    rewind(errs);
    got = (ssize_t) fread(said, 1, sizeof(said) - 1, errs);
    assertf(got >= 0);
    said[got] = '\0';
    if (strstr(said, "Program terminated") == NULL) {
      printf("  FAIL: %s said \"%s\" instead of naming the termination\n",
             cases[i].name, said);
      err = 1;
    }
    fclose(errs);
  }
  return st_verdict("sigterm self-test", err);
}
#endif

/* Eight FTP workers and the crawl thread each add STATRECV_ROUNDS times, so a
   plain += drops some and the total comes up short. -M reads that total. */
#define STATRECV_THREADS 8
#define STATRECV_ROUNDS 100000

static void statrecv_thread(void *arg) {
  int i;

  (void) arg;
  for (i = 0; i < STATRECV_ROUNDS; i++)
    hts_stat_recv_add(1);
}

static int st_statrecv(httrackp *opt, int argc, char **argv) {
  const LLint expected = (LLint) (STATRECV_THREADS + 1) * STATRECV_ROUNDS;
  const LLint recv_was = hts_stat_recv_get();
  LLint total;
  int err = 0;
  int i;

  hts_stat_recv_set(0);
  for (i = 0; i < STATRECV_THREADS; i++) {
    if (hts_newthread_checked(statrecv_thread, NULL) != 0) {
      fprintf(stderr, "statrecv: cannot spawn\n");
      htsthread_wait(); /* a spawned worker would else add to the total below */
      hts_stat_recv_set(recv_was);
      return 1;
    }
  }
  statrecv_thread(NULL); /* the crawl thread's own share, as hts_read() adds */
  htsthread_wait();
  total = hts_stat_recv_get();
  if (total != expected) {
    fprintf(stderr,
            "statrecv: the counter holds " LLintP " of " LLintP
            " bytes added, so " LLintP " adds were lost\n",
            total, expected, expected - total);
    err = 1;
  }

  /* the case above trusts the setter to have zeroed the total */
  hts_stat_recv_set(recv_was + 1);
  if (hts_stat_recv_get() != recv_was + 1) {
    fprintf(stderr, "statrecv: the setter did not take\n");
    err = 1;
  }

  /* a front end reads the published copy, and nothing else does */
  hts_stat_recv_publish();
  if (HTS_STAT.HTS_TOTAL_RECV != recv_was + 1) {
    fprintf(stderr,
            "statrecv: the published total is " LLintP ", not " LLintP "\n",
            (LLint) HTS_STAT.HTS_TOTAL_RECV, recv_was + 1);
    err = 1;
  }
  hts_stat_recv_set(recv_was);
  hts_stat_recv_publish();

  return st_verdict("statrecv", err);
}

/* An overrun or a stray NUL must disturb this byte. */
#define QUERYPARAM_POISON 'Z'

/* Prints the value %[param] looks up as [value], or "(none)" for no such key.
   The buffer is poisoned first, so a stray NUL, a missing one and a write past
   the size all show. */
static int st_queryparam(httrackp *opt, int argc, char **argv) {
  char buff[256];
  size_t size = sizeof(buff);
  const char *overrun = "";
  hts_boolean found;
  size_t i;

  if (argc < 2 || argc > 3) {
    fprintf(stderr, "queryparam: takes a url, a name and an optional size\n");
    return 1;
  }
  if (argc == 3) {
    size = (size_t) atoi(argv[2]);
    if (size < 1 || size > sizeof(buff)) {
      fprintf(stderr, "queryparam: the size is 1..%u\n",
              (unsigned) sizeof(buff));
      return 1;
    }
  }
  memset(buff, QUERYPARAM_POISON, sizeof(buff));
  found = url_query_value(argv[0], argv[1], hts_buf_at(buff, size));
  for (i = size; i < sizeof(buff); i++) {
    if (buff[i] != QUERYPARAM_POISON)
      overrun = " OVERRUN";
  }
  if (memchr(buff, '\0', size) == NULL) {
    printf("UNTERMINATED%s\n", overrun);
    return 1;
  }
  if (found) {
    printf("[%s]%s\n", buff, overrun);
  } else {
    /* The lookup empties the buffer whether or not it finds the key. */
    printf("(none)%s%s\n", buff[0] != '\0' ? " NOT-EMPTIED" : "", overrun);
  }
  return 0;
}

/* Every size reads the same field and clips its value to size - 1 bytes, so
   the widest read is the oracle for the narrow ones. */
static void querysweep_one(parsediff_stats *st, const char *url,
                           const char *name) {
  static const size_t sizes[] = {1, 2, 4, 63, 64, 65, 254, 255};
  char oracle[256];
  hts_boolean oracle_found;
  size_t i;

  memset(oracle, QUERYPARAM_POISON, sizeof(oracle));
  oracle_found = url_query_value(url, name, HTS_BUF(oracle));
  if (memchr(oracle, '\0', sizeof(oracle)) == NULL) {
    parsediff_fail(st, "url_query_value left no terminator", url, name, "", "");
    return;
  }
  for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
    const size_t size = sizes[i];
    char buff[256];
    hts_boolean found;
    size_t j;

    st->cases++;
    memset(buff, QUERYPARAM_POISON, sizeof(buff));
    found = url_query_value(url, name, hts_buf_at(buff, size));
    for (j = size; j < sizeof(buff); j++) {
      if (buff[j] != QUERYPARAM_POISON) {
        parsediff_fail(st, "url_query_value wrote past the size", url, name,
                       oracle, "");
        break;
      }
    }
    if (memchr(buff, '\0', size) == NULL) {
      parsediff_fail(st, "url_query_value left no terminator", url, name,
                     oracle, "");
    } else if (found != oracle_found || strlen(buff) >= size ||
               strncmp(buff, oracle, size - 1) != 0) {
      parsediff_fail(st, "url_query_value clipped wrong", url, name, oracle,
                     buff);
    }
  }
}

/* Nothing in fuzz/ reaches url_query_value, so these queries are generated. */
static int st_querysweep(httrackp *opt, int argc, char **argv) {
  static const char *const names[] = {"id", "a", "sid", "", "x?id"};
  static const char *const alphabet[] = {"a", "=",   "&",   "%",   "?",  ";",
                                         "#", "+",   " ",   "sid", "id", "/",
                                         "1", "%41", "abc", "x"};
  /* These field lengths straddle the buffer sizes above. */
  static const size_t lengths[] = {63, 64, 65, 254, 255, 256, 300};
  parsediff_stats st = {0, 0};
  uint32_t seed = 1872;
  size_t i, j;
  int r;

  for (i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
    char *run = parsediff_run('x', lengths[i]);
    String q = STRING_EMPTY;

    StringCat(q, "/p?a=1&id=");
    StringCat(q, run);
    StringCat(q, "&");
    StringCat(q, run);
    StringCat(q, "=v");
    for (j = 0; j < sizeof(names) / sizeof(names[0]); j++)
      querysweep_one(&st, StringBuff(q), names[j]);
    querysweep_one(&st, StringBuff(q), run);
    StringFree(q);
    freet(run);
  }
  for (r = 0; r < 4000; r++) {
    String q = STRING_EMPTY;

    StringCat(q, "/p?");
    parsediff_random(&q, &seed, alphabet,
                     sizeof(alphabet) / sizeof(alphabet[0]), 24);
    for (j = 0; j < sizeof(names) / sizeof(names[0]); j++)
      querysweep_one(&st, StringBuff(q), names[j]);
    StringFree(q);
  }
  printf("querysweep: %lu cases, %lu failures\n", st.cases, st.failures);
  if (st.failures == 0)
    printf("querysweep: OK\n");
  return st.failures != 0;
}

/* Prints each field of argv[0] as [key] or [key|value], because '|' shows
   where the key ends. */
static int st_querynext(httrackp *opt, int argc, char **argv) {
  const char *cur;
  hts_query_field f;
  String out = STRING_EMPTY;
  int bad = 0;

  if (argc > 1) {
    fprintf(stderr, "querynext: takes one query\n");
    return 1;
  }
  for (cur = argc == 1 ? argv[0] : ""; hts_query_next(&cur, &f);) {
    StringAddchar(out, '[');
    StringCatSpan(&out, f.key);
    bad |= f.whole.p != f.key.p;
    if (hts_span_present(f.val)) {
      StringAddchar(out, '|');
      StringCatSpan(&out, f.val);
      bad |= f.whole.len != f.key.len + 1 + f.val.len ||
             f.val.p != f.key.p + f.key.len + 1;
    } else {
      bad |= f.whole.len != f.key.len || f.val.len != 0;
    }
    StringAddchar(out, ']');
  }
  printf("%s%s\n", StringBuff(out), bad ? " BADLEN" : "");
  StringFree(out);
  return bad;
}

/* Prints fil_normalized_filtered() of argv[0], stripping argv[1]'s keys. */
static int st_normfil(httrackp *opt, int argc, char **argv) {
  char dest[HTS_URLMAXSIZE * 2];

  if (argc < 1 || argc > 2 || strlen(argv[0]) >= HTS_URLMAXSIZE) {
    fprintf(stderr, "normfil: takes a path and an optional strip list\n");
    return 1;
  }
  printf("[%s]\n",
         fil_normalized_filtered(argv[0], dest, argc == 2 ? argv[1] : NULL));
  return 0;
}

/* Prints argv[0] after unescape_http_unharm(), in the mode the link parser
   uses for the path of a link. */
static int st_unharm(httrackp *opt, int argc, char **argv) {
  char dest[HTS_URLMAXSIZE * 2];

  if (argc != 1 || strlen(argv[0]) >= sizeof(dest)) {
    fprintf(stderr, "unharm: takes one path\n");
    return 1;
  }
  printf("[%s]\n", unescape_http_unharm(dest, sizeof(dest), argv[0], 1 | 2));
  return 0;
}

/* The server decodes the request path one time only, so a partial decode done
   first must leave the result of the full decode unchanged, and must not grow
   the string. Checked for every sequence of one to five of the pieces below,
   under each value of no_high. */
static int st_unharmsweep(httrackp *opt, int argc, char **argv) {
  static const char *const alphabet[] = {
      "%", "2", "e", "g", "%32", "%65", "%45", "%67", "%2f", "%25", "%e9"};

  enum { NALPHA = sizeof(alphabet) / sizeof(alphabet[0]), MAXTOK = 5 };

  parsediff_stats st = {0, 0};
  int ntok;

  for (ntok = 1; ntok <= MAXTOK; ntok++) {
    int pick[MAXTOK] = {0};
    int i;

    do {
      char in[MAXTOK * 3 + 1], part[sizeof(in)], want[sizeof(in)];
      char got[sizeof(in)];
      int no_high;

      in[0] = '\0';
      for (i = 0; i < ntok; i++)
        strcatbuff(in, alphabet[pick[i]]);
      unescape_http(want, sizeof(want), in);
      for (no_high = 0; no_high < 4; no_high++) {
        st.cases++;
        unescape_http_unharm(part, sizeof(part), in, no_high);
        unescape_http(got, sizeof(got), part);
        if (strcmp(got, want) != 0 || strlen(part) > strlen(in))
          parsediff_fail(&st, "unescape_http_unharm", in, part, want, got);
      }
      /* step to the next sequence: pick[] is a counter in base NALPHA */
      for (i = 0; i < ntok && ++pick[i] == NALPHA; i++)
        pick[i] = 0;
    } while (i < ntok);
  }
  printf("unharmsweep: %lu cases, %lu failures\n", st.cases, st.failures);
  if (st.failures == 0)
    printf("unharmsweep: OK\n");
  return st.failures != 0;
}

/* This is the old --strip-query rule matcher. */
static int legacy_hts_query_key_stripped(hts_span key, const char *strip) {
  const char *p = strip;

  while (*p != '\0') {
    const char *start = p;
    size_t toklen;

    while (*p != '\0' && *p != ',')
      p++;
    toklen = (size_t) (p - start);
    while (toklen > 0 && *start == ' ') {
      start++;
      toklen--;
    }
    while (toklen > 0 && start[toklen - 1] == ' ')
      toklen--;
    if (toklen == 1 && start[0] == '*')
      return 1;
    if (toklen == key.len && memcmp(start, key.p, key.len) == 0)
      return 1;
    if (*p == ',')
      p++;
  }
  return 0;
}

/* spandiff compares the frozen old rule parsers with the span-based ones. */

static const char *legacy_hts_query_strip_keys(const char *rules,
                                               const char *adr, const char *fil,
                                               hts_buf dest) {
  const char *p, *q;
  const char *result = NULL;
  char BIGSTK url[HTS_URLMAXSIZE * 4];

  if (rules == NULL || *rules == '\0' || dest.size == 0)
    return NULL;
  (void) strclipbuff(url, sizeof(url), jump_normalized_const(adr));
  if (fil[0] != '/')
    (void) strclipbuff(&url[strlen(url)], sizeof(url) - strlen(url), "/");
  q = strchr(fil, '?');
  {
    const size_t room = sizeof(url) - strlen(url) - 1;
    const size_t fillen = q != NULL ? (size_t) (q - fil) : strlen(fil);

    strlncatbuff(url, fil, sizeof(url), fillen < room ? fillen : room);
  }
  for (p = rules; *p != '\0';) {
    const char *const line = p;
    const char *eol, *eq, *keys;
    char BIGSTK pat[HTS_URLMAXSIZE * 2];

    while (*p != '\0' && *p != '\n')
      p++;
    eol = p;
    if (*p == '\n')
      p++;
    if (eol == line)
      continue;
    eq = memchr(line, '=', (size_t) (eol - line));
    if (eq != NULL) {
      size_t patlen = (size_t) (eq - line);

      if (patlen >= sizeof(pat))
        patlen = sizeof(pat) - 1;
      memcpy(pat, line, patlen);
      pat[patlen] = '\0';
      keys = eq + 1;
    } else {
      pat[0] = '*';
      pat[1] = '\0';
      keys = line;
    }
    if (strjoker(url, pat, NULL, NULL) != NULL) {
      size_t klen = (size_t) (eol - keys);

      if (klen >= dest.size)
        klen = dest.size - 1;
      memcpy(dest.p, keys, klen);
      dest.p[klen] = '\0';
      result = dest.p;
    }
  }
  return result;
}

static const char *legacy_hts_host_alias_match(const char *rules,
                                               const char *host,
                                               const char *full,
                                               hts_boolean collapse_www,
                                               size_t *canonlen) {
  const char *p;
  const char *canon = NULL;

  for (p = rules; *p != '\0';) {
    const char *const line = p;
    const char *eol, *eq, *pat;

    while (*p != '\0' && *p != '\n')
      p++;
    eol = p;
    if (*p == '\n')
      p++;
    eq = memchr(line, '=', (size_t) (eol - line));
    if (eq == NULL || eq == line || eq + 1 == eol)
      continue;
    for (pat = line; pat < eq;) {
      const char *const sep = memchr(pat, ',', (size_t) (eq - pat));
      const char *const end = sep != NULL ? sep : eq;
      const char *start = pat;
      size_t len = (size_t) (end - pat);
      char BIGSTK glob[HTS_URLMAXSIZE * 2];

      while (len > 0 && (*start == ' ' || *start == '\t')) {
        start++;
        len--;
      }
      while (len > 0 && (start[len - 1] == ' ' || start[len - 1] == '\t' ||
                         start[len - 1] == '/'))
        len--;
      if (len != 0 && len < sizeof(glob)) {
        char *ghost;

        memcpy(glob, start, len);
        glob[len] = '\0';
        ghost = glob + (jump_protocol_const(glob) - glob);
        if (collapse_www) {
          const char *const bare = jump_normalized_const(ghost);

          if (bare != ghost)
            memmove(ghost, bare, strlen(bare) + 1);
        }
        if (strjoker(strstr(glob, "://") != NULL ? full : host,
                     strstr(glob, "://") != NULL ? glob : ghost, NULL,
                     NULL) != NULL) {
          const char *end = eol;

          canon = eq + 1;
          while (canon < end && (*canon == ' ' || *canon == '\t'))
            canon++;
          while (end > canon &&
                 (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '/'))
            end--;
          *canonlen = (size_t) (end - canon);
          break;
        }
      }
      pat = end + 1;
    }
  }
  return canon;
}

static hts_boolean legacy_hts_host_alias_token_ok(hts_span tok,
                                                  hts_boolean glob) {
  char BIGSTK buff[HTS_URLMAXSIZE * 2];
  const char *host;
  size_t len;

  while (tok.len > 0 && (*tok.p == ' ' || *tok.p == '\t'))
    tok = hts_span_skip(tok, 1);
  while (tok.len > 0 &&
         (tok.p[tok.len - 1] == ' ' || tok.p[tok.len - 1] == '\t'))
    tok.len--;
  len = tok.len;
  if (len == 0 || len >= sizeof(buff))
    return HTS_FALSE;
  memcpy(buff, tok.p, len);
  buff[len] = '\0';
  while (len > 0 && buff[len - 1] == '/')
    buff[--len] = '\0';
  host = glob && strstr(buff, "://") != NULL ? strstr(buff, "://") + 3
                                             : jump_protocol_const(buff);
  if (*host == '\0' || strcmp(host, "primary") == 0)
    return HTS_FALSE;
  if (strchr(host, '/') != NULL)
    return HTS_FALSE;
  for (; *host != '\0'; host++) {
    if ((unsigned char) *host < ' ' || *host == '\x7f')
      return HTS_FALSE;
    if (strchr(glob ? "=# " : "=,*?();\\#@ ", *host) != NULL)
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

static hts_boolean legacy_hts_host_alias_rule_ok(const char *rule) {
  const char *const eq = rule != NULL ? strchr(rule, '=') : NULL;
  const char *pat;

  if (eq == NULL || eq == rule || eq[1] == '\0')
    return HTS_FALSE;
  if (!legacy_hts_host_alias_token_ok(hts_span_of(eq + 1), HTS_FALSE))
    return HTS_FALSE;
  for (pat = rule; pat < eq;) {
    const char *const sep = memchr(pat, ',', (size_t) (eq - pat));
    const char *const end = sep != NULL ? sep : eq;

    if (!legacy_hts_host_alias_token_ok(hts_span_between(pat, end), HTS_TRUE))
      return HTS_FALSE;
    pat = end + 1;
  }
  return HTS_TRUE;
}

static const char *legacy_hts_host_alias_looping(const char *rules,
                                                 hts_boolean collapse_www,
                                                 hts_buf dest) {
  const char *p;

  if (rules == NULL || dest.size == 0)
    return NULL;
  for (p = rules; *p != '\0';) {
    const char *const line = p;
    const char *eol, *eq;

    while (*p != '\0' && *p != '\n')
      p++;
    eol = p;
    if (*p == '\n')
      p++;
    eq = memchr(line, '=', (size_t) (eol - line));
    if (eq == NULL || eq + 1 == eol)
      continue;
    {
      const size_t len = (size_t) (eol - eq - 1);
      char BIGSTK canon[HTS_URLMAXSIZE * 2], tmp[HTS_URLMAXSIZE * 2];
      hts_boolean settled;

      if (len >= sizeof(canon))
        continue;
      memcpy(canon, eq + 1, len);
      canon[len] = '\0';
      (void) !hts_host_alias_resolve(rules, canon, collapse_www, HTS_BUF(tmp),
                                     &settled);
      if (!settled) {
        if (strlen(canon) >= dest.size)
          continue;
        hts_buf_cpy(dest, canon);
        return dest.p;
      }
    }
  }
  return NULL;
}

static void spandiff_one(parsediff_stats *st, const char *rules,
                         const char *longhost, const char *longfil) {
  static const char *const keys[] = {"",      "a",         "sid",    "*",
                                     "a.com", " ",         "x",      "utm",
                                     "b",     "www.a.com", "a.com/", NULL};
  /* NULL in an {adr, fil} pair means longhost or longfil. */
  static const char *const adrs[] = {
      "a.com", "/p?sid=1&a=2", "www.a.com", "x",     "http://b", "/x/y?z", "",
      "",      NULL,           "/p?utm=1",  "a.com", NULL};
  /* NULL in a {host, full} pair means longhost. */
  static const char *const hosts[] = {
      "a.com", "http://a.com", "www.a.com", "https://www.a.com",
      "b",     "ftp://b",      "",          "http://",
      "x.com", "http://x.com", NULL,        NULL};
  static const size_t sizes[] = {1, 2, 8, 4096};
  size_t i, j;
  int www;
  hts_span rest = hts_span_of(rules);
  hts_span line;

  for (i = 0; keys[i] != NULL; i++) {
    st->cases++;
    if (hts_query_key_stripped(hts_span_of(keys[i]), rules) !=
        (legacy_hts_query_key_stripped(hts_span_of(keys[i]), rules) != 0))
      parsediff_fail(st, "hts_query_key_stripped", rules, keys[i], "", "");
  }
  for (i = 0; i < sizeof(adrs) / sizeof(adrs[0]); i += 2) {
    const char *const adr = adrs[i] != NULL ? adrs[i] : longhost;
    const char *const fil = adrs[i + 1] != NULL ? adrs[i + 1] : longfil;

    for (j = 0; j < sizeof(sizes) / sizeof(sizes[0]); j++) {
      char o[4096], n[4096];
      const char *ro, *rn;

      memset(o, 'O', sizeof(o));
      memset(n, 'O', sizeof(n));
      st->cases++;
      ro =
          legacy_hts_query_strip_keys(rules, adr, fil, hts_buf_at(o, sizes[j]));
      rn = hts_query_strip_keys(rules, adr, fil, hts_buf_at(n, sizes[j]));
      if ((ro == NULL) != (rn == NULL) ||
          (ro != NULL && (rn != n || strcmp(o, n) != 0)))
        parsediff_fail(st, "hts_query_strip_keys", rules, adr,
                       ro != NULL ? o : "(none)", rn != NULL ? n : "(none)");
    }
  }
  for (i = 0; i < sizeof(hosts) / sizeof(hosts[0]); i += 2) {
    const char *const host = hosts[i] != NULL ? hosts[i] : longhost;
    const char *const full = hosts[i + 1] != NULL ? hosts[i + 1] : longhost;

    for (www = 0; www < 2; www++) {
      size_t lo = 0, ln = 0;
      const char *const co =
          legacy_hts_host_alias_match(rules, host, full, www, &lo);
      const char *const cn = hts_host_alias_match(rules, host, full, www, &ln);

      st->cases++;
      if (co != cn || (co != NULL && lo != ln))
        parsediff_fail(st, "hts_host_alias_match", rules, host, "", "");
    }
  }
  st->cases++;
  if (hts_host_alias_rule_ok(rules) != legacy_hts_host_alias_rule_ok(rules))
    parsediff_fail(st, "hts_host_alias_rule_ok", rules, "", "", "");
  for (www = 0; www < 2; www++) {
    for (j = 0; j < sizeof(sizes) / sizeof(sizes[0]); j++) {
      char o[4096], n[4096];
      const char *ro, *rn;

      memset(o, 'O', sizeof(o));
      memset(n, 'O', sizeof(n));
      st->cases++;
      ro = legacy_hts_host_alias_looping(rules, www, hts_buf_at(o, sizes[j]));
      rn = hts_host_alias_looping(rules, www, hts_buf_at(n, sizes[j]));
      if ((ro == NULL) != (rn == NULL) || (rn != NULL && rn != n) ||
          memcmp(o, n, sizeof(o)) != 0)
        parsediff_fail(st, "hts_host_alias_looping", rules, "",
                       ro != NULL ? o : "(none)", rn != NULL ? n : "(none)");
    }
  }
  /* each line alone, which is what --host-alias hands the validator */
  while (hts_span_next_in(&rest, '\n', &line)) {
    char *one = malloct(line.len + 1);

    assertf(one != NULL);
    (void) !hts_buf_put_span_clip(hts_buf_at(one, line.len + 1), line);
    st->cases++;
    if (hts_host_alias_rule_ok(one) != legacy_hts_host_alias_rule_ok(one))
      parsediff_fail(st, "hts_host_alias_rule_ok", one, "line", "", "");
    freet(one);
  }
}

static int st_spandiff(httrackp *opt, int argc, char **argv) {
  static const char *const hand[] = {"",
                                     "\n",
                                     "\n\n",
                                     "=",
                                     "==",
                                     ",",
                                     ",=a.com",
                                     "a.com,=b",
                                     "a.com=",
                                     "=a.com",
                                     "a.com=b.com",
                                     " a.com = b.com ",
                                     "\ta.com\t=\tb.com/\t",
                                     "a.com/=b.com//",
                                     "a.com/ /=b.com/ /",
                                     "a.com /=b.com",
                                     "www.a.com=b",
                                     "a.com=www.b",
                                     "http://a.com=b",
                                     "*://a.com=b",
                                     "https://*=b",
                                     "a.com,b,x.com=c",
                                     "x,,a.com=c",
                                     "a.com=b=c",
                                     "a.com=b,c",
                                     "a.com=b\na.com=c",
                                     "a.com=b\n\na.com=",
                                     "a.com=b\n",
                                     "\na.com=b",
                                     "a.com=primary",
                                     "a.com=b/c",
                                     "a.com=user@b",
                                     "*=b",
                                     "*.com=b",
                                     "sid",
                                     "sid,utm",
                                     " sid , utm ",
                                     "*",
                                     " * ",
                                     "a,,b",
                                     "a,",
                                     ",a",
                                     " ",
                                     "*=sid",
                                     "a.com/*=sid\n*=utm",
                                     "*a.com*=sid,a\nx*=",
                                     "x/y*=z",
                                     "=sid",
                                     "a.com=b\r",
                                     "a.com\r=b",
                                     "a=",
                                     "=",
                                     "a=\n=b",
                                     "a.com=b.com\nb.com=a.com",
                                     "x=a.com\na.com=b.com\nb.com=a.com",
                                     "=a\na=b\nb=a",
                                     "a=b\nb=c\nc=d\nd=e\ne=f\nf=g\ng=h\nh="
                                     "i\ni=j\nj=k",
                                     "a=b\nb=c\nc=d\nd=e\ne=f\nf=g\ng=h\nh="
                                     "i\ni=j",
                                     "a=b\r\nb=a\r\n",
                                     "a b c",
                                     "a  b ",
                                     "  ",
                                     NULL};
  /* Runs around the 2048-byte pattern and glob buffers. */
  static const size_t lengths[] = {2045, 2046, 2047, 2048, 2049};
  static const char *const alphabet[] = {
      "a.com", "b",  "x",     "*",       "=",   ",",   "\n",  " ",
      "\t",    "/",  "www.",  "http://", "sid", "utm", "a",   "?",
      "*.com", "//", "x.com", "primary", "@",   "\r",  "://", ""};
  parsediff_stats st = {0, 0};
  uint32_t seed = 546;
  size_t i;
  int r;
  char *longhost = parsediff_run('x', 2047);
  String longfil = STRING_EMPTY;

  /* Only a clipped pattern, a.com/ followed by *x..x, matches this path,
     because strjoker refuses a longer pattern. */
  StringCat(longfil, "/");
  StringMemcat(longfil, longhost, 2040);
  /* A span may hold a NUL, and no trim set matches one. */
  {
    static const char nul[] = " a\0b ";
    const hts_span s = {nul, sizeof(nul) - 1};
    hts_span rest = s, f, t;
    char d[8];

    t = hts_span_trim(s, " ab", " ab");
    if (t.p != nul + 2 || t.len != 1)
      parsediff_fail(&st, "hts_span_trim NUL", "' a\\0b '", "", "", "");
    if (!hts_span_next_in(&rest, '\0', &f) || f.len != 2 ||
        !hts_span_next_in(&rest, '\0', &f) || f.p != nul + 3 || f.len != 2 ||
        hts_span_next_in(&rest, '\0', &f))
      parsediff_fail(&st, "hts_span_next_in NUL", "' a\\0b '", "", "", "");
    if (!hts_span_copy(s, d, sizeof(d)) || memcmp(d, nul, sizeof(nul)) != 0)
      parsediff_fail(&st, "hts_span_copy NUL", "' a\\0b '", "", "", "");
  }
  /* No NUL follows these bytes, so an over-read shows under ASan. */
  {
    static const char text[] = " a,b=c/";
    const size_t len = sizeof(text) - 1;
    char *buf = malloct(len);
    hts_span s, rest, f, h, t;
    char d[sizeof(text)];
    size_t n = 0;

    assertf(buf != NULL);
    memcpy(buf, text, len);
    s = hts_span_at(buf, len);
    for (rest = s; hts_span_next_in(&rest, ',', &f);)
      n++;
    if (n != 2 || f.p != buf + 3 || f.len != len - 3)
      parsediff_fail(&st, "hts_span_next_in unterminated", text, "", "", "");
    if (hts_span_split(f, ';', &h, &t) || !hts_span_split(f, '=', &h, &t) ||
        t.p != buf + 5 || t.len != 2)
      parsediff_fail(&st, "hts_span_split unterminated", text, "", "", "");
    t = hts_span_trim(s, " ", "/");
    if (t.p != buf + 1 || t.len != len - 2)
      parsediff_fail(&st, "hts_span_trim unterminated", text, "", "", "");
    if (!hts_span_copy(s, d, sizeof(d)) || strcmp(d, text) != 0)
      parsediff_fail(&st, "hts_span_copy unterminated", text, "", "", "");
    freet(buf);
  }
  for (i = 0; hand[i] != NULL; i++)
    spandiff_one(&st, hand[i], longhost, StringBuff(longfil));
  for (i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
    static const char *const shapes[] = {
        "%s=b.com",  "%s/=b.com",    "%s =b.com",    " %s=b.com", "a.com=%s",
        "a.com=%s/", "%s*=sid",      "%s=sid",       "sid,%s",    "*=%s",
        "%s",        "b,%s,c=a.com", "a.com/*%s=sid"};
    char *run = parsediff_run('x', lengths[i]);
    size_t k;

    for (k = 0; k < sizeof(shapes) / sizeof(shapes[0]); k++) {
      const char *const at = strstr(shapes[k], "%s");
      String rules = STRING_EMPTY;

      StringMemcat(rules, shapes[k], (size_t) (at - shapes[k]));
      StringCat(rules, run);
      StringCat(rules, at + 2);
      spandiff_one(&st, StringBuff(rules), longhost, StringBuff(longfil));
      if (strncmp(shapes[k], "a.com/*", 7) == 0) {
        char o[8], n[8];

        if (legacy_hts_query_strip_keys(StringBuff(rules), "a.com",
                                        StringBuff(longfil),
                                        HTS_BUF(o)) == NULL ||
            hts_query_strip_keys(StringBuff(rules), "a.com",
                                 StringBuff(longfil), HTS_BUF(n)) == NULL)
          parsediff_fail(&st, "clipped pattern matches", StringBuff(rules),
                         "a.com", "", "");
      }
      StringFree(rules);
    }
    /* A loop that a clipped copy of the too-long first target would join. */
    {
      const size_t scheme = strlen("http://");
      String rules = STRING_EMPTY;

      StringCat(rules, "a=http://");
      StringMemcat(rules, run, lengths[i] - scheme);
      StringCat(rules, "\nhttp://");
      StringMemcat(rules, run, lengths[i] - scheme - 1);
      StringCat(rules, "=b\nb=http://");
      StringMemcat(rules, run, lengths[i] - scheme - 1);
      spandiff_one(&st, StringBuff(rules), longhost, StringBuff(longfil));
      StringFree(rules);
    }
    freet(run);
  }
  for (r = 0; r < 6000; r++) {
    String rules = STRING_EMPTY;

    parsediff_random(&rules, &seed, alphabet,
                     sizeof(alphabet) / sizeof(alphabet[0]), 16);
    spandiff_one(&st, StringBuff(rules) != NULL ? StringBuff(rules) : "",
                 longhost, StringBuff(longfil));
    StringFree(rules);
  }
  freet(longhost);
  StringFree(longfil);
  printf("spandiff: %lu cases, %lu failures\n", st.cases, st.failures);
  if (st.failures == 0)
    printf("spandiff: OK\n");
  return st.failures != 0;
}

/* CR and LF print as \r and \n, which Windows text-mode stdout leaves alone. */
static void span_add_visible(String *out, hts_span s) {
  size_t i;

  for (i = 0; i < s.len; i++) {
    if (s.p[i] == '\r')
      StringCat(*out, "\\r");
    else if (s.p[i] == '\n')
      StringCat(*out, "\\n");
    else
      StringAddchar(*out, s.p[i]);
  }
}

/* N if P is WANT, for checking what HTS_SIZED passes. */
static size_t st_sized(const char *p, size_t n, const char *want) {
  return p == want ? n : 0;
}

/* buf [tail-overrun]: the sizes HTS_BUF, HTS_BUF_N, HTS_SIZED, hts_buf_skip and
   hts_buf_none give. tail-overrun takes a tail with no byte left, which must
   abort. */
static int st_buf(httrackp *opt, int argc, char **argv) {
  struct {
    char f[7];
    char g[64];
  } st;

  char a[32];
  const hts_buf b = HTS_BUF(a);
  hts_buf t;
  int bad = 0;

  (void) opt;
  if (argc >= 1 && strcmp(argv[0], "tail-overrun") == 0)
    (void) hts_buf_skip(b, b.size);
  if (b.p != a || b.size != sizeof(a) || HTS_BUF(st.f).p != st.f ||
      HTS_BUF(st.f).size != 7 || HTS_BUF_N(st.g, 64).size != 64 ||
      HTS_BUF_N(a, 1).p != a || HTS_BUF_N(a, 1).size != 1 ||
      st_sized(HTS_SIZED(a), a) != 32 || st_sized(HTS_SIZED(st.f), st.f) != 7) {
    printf("buf: wrong array size\n");
    bad = 1;
  }
  t = hts_buf_skip(b, 0);
  if (t.p != a || t.size != 32) {
    printf("buf: tail 0 moved\n");
    bad = 1;
  }
  t = hts_buf_skip(b, 31);
  if (t.p != a + 31 || t.size != 1) {
    printf("buf: tail 31 is %d bytes\n", (int) t.size);
    bad = 1;
  }
  /* a size-0 buffer is not the absent one */
  if (!hts_buf_is_none(hts_buf_none()) || hts_buf_none().size != 0 ||
      hts_buf_is_none(b) || hts_buf_is_none(hts_buf_at(a, 0))) {
    printf("buf: hts_buf_none is not the absent buffer\n");
    bad = 1;
  }
  if (!bad)
    printf("buf: OK\n");
  return bad;
}

/* Announce the line of a call that must abort, before it aborts. */
static void st_abort_line(int line) {
  printf("aborts at line %d\n", line);
  fflush(stdout);
}

/* bufwrite [cpy|cat|catn|unterminated[-cpy|-catn]]: the hts_buf write helpers.
   An argument overflows that helper, which must abort at the line it prints. */
static int st_bufwrite(httrackp *opt, int argc, char **argv) {
  struct {
    char name[12]; /* not pointer-sized, so MSVC sees an array */
    char secret[16];
  } r;

  char a[8], big[16], out[64];
  const hts_buf b = HTS_BUF_N(big, 6);
  const char *const mode = argc >= 1 ? argv[0] : "";
  int bad = 0;

  (void) opt;
  memset(r.name, 'N', sizeof(r.name));
  strcpybuff(r.secret, "SECRET");
  out[0] = '\0';
  memset(big, 'X', sizeof(big));
  big[0] = '\0';
  if (strcmp(mode, "cpy") == 0) {
    st_abort_line(__LINE__ + 1);
    hts_buf_cpy(b, "abcdef");
  }
  if (strcmp(mode, "cat") == 0) {
    st_abort_line(__LINE__ + 1);
    hts_buf_cat(HTS_BUF_N(big, 4), "abcd");
  }
  if (strcmp(mode, "catn") == 0) {
    st_abort_line(__LINE__ + 1);
    hts_buf_catn(HTS_BUF_N(big, 2), "abcd", 2);
  }
  if (strcmp(mode, "unterminated") == 0) {
    st_abort_line(__LINE__ + 1);
    hts_buf_cat(HTS_BUF(out), r.name);
  }
  if (strcmp(mode, "unterminated-cpy") == 0) {
    st_abort_line(__LINE__ + 1);
    hts_buf_cpy(HTS_BUF(out), r.name);
  }
  if (strcmp(mode, "unterminated-catn") == 0) {
    st_abort_line(__LINE__ + 1);
    hts_buf_catn(HTS_BUF(out), r.name, 4);
  }
  memset(big, 'X', sizeof(big));
  hts_buf_cpy(b, "ab");
  hts_buf_cat(b, "c");
  hts_buf_catn(b, "dxyz", 2);
  bad |= strcmp(big, "abcdx") != 0 || big[6] != 'X';
  hts_buf_cpy(HTS_BUF(a), "1234567");
  bad |= strcmp(a, "1234567") != 0;
  memset(big, 'Y', sizeof(big));
  bad |= !hts_buf_cpy_clip(b, "12345") || strcmp(big, "12345") != 0;
  memset(big, 'Z', sizeof(big));
  bad |= hts_buf_cpy_clip(b, "abcdef") || strcmp(big, "abcde") != 0;
  memset(big, 'Y', sizeof(big));
  bad |= !hts_buf_printf(b, "%d-%s", 12, "ab") || strcmp(big, "12-ab") != 0;
  memset(big, 'Z', sizeof(big));
  bad |= hts_buf_printf(b, "%d+%s", 34, "cde") || strcmp(big, "34+cd") != 0;
  memset(big, 'Y', sizeof(big));
  hts_buf_printf_clip(b, "%s", "uvwxyz");
  bad |= strcmp(big, "uvwxy") != 0 || big[6] != 'Y';
  /* put_span: the span stops before the source's NUL, and a misfit is "" */
  memset(big, 'Y', sizeof(big));
  bad |= !hts_buf_put_span(b, hts_span_at("abcdefgh", 5)) ||
         strcmp(big, "abcde") != 0 || big[6] != 'Y';
  memset(big, 'Z', sizeof(big));
  bad |= hts_buf_put_span(b, hts_span_at("abcdefgh", 6)) || big[0] != '\0' ||
         big[1] != 'Z';
  memset(big, 'Y', sizeof(big));
  bad |= !hts_buf_put_span(b, hts_span_at("", 0)) || big[0] != '\0' ||
         big[1] != 'Y';
  memset(big, 'Z', sizeof(big));
  bad |=
      hts_buf_put_span(hts_buf_at(big, 0), hts_span_at("", 0)) || big[0] != 'Z';
  /* put_span_clip: a misfit keeps its first size - 1 bytes */
  memset(big, 'Y', sizeof(big));
  bad |= !hts_buf_put_span_clip(b, hts_span_at("abcdefgh", 5)) ||
         strcmp(big, "abcde") != 0 || big[6] != 'Y';
  memset(big, 'Z', sizeof(big));
  bad |= hts_buf_put_span_clip(b, hts_span_at("abcdefgh", 6)) ||
         strcmp(big, "abcde") != 0 || big[6] != 'Z';
  memset(big, 'Z', sizeof(big));
  bad |= hts_buf_put_span_clip(hts_buf_at(big, 0), hts_span_at("a", 1)) ||
         hts_buf_put_span_clip(hts_buf_at(big, 0), hts_span_at("", 0)) ||
         big[0] != 'Z';
  /* hts_span_dup copies exactly the span, including an inner NUL. */
  {
    char *d = hts_span_dup(hts_span_at("ab\0cdef", 4));
    char *e = hts_span_dup(hts_span_at("x", 0));

    bad |= d == NULL || memcmp(d, "ab\0c", 5) != 0 || e == NULL || e[0] != '\0';
    freet(d);
    freet(e);
  }
  printf(bad ? "bufwrite: FAILED\n" : "bufwrite: OK\n");
  return bad;
}

/* Fill B with 'P' and its canary with 'C', then copy TEXT in unless NULL. */
static void st_buftry_reset(char *b, size_t size, const char *text) {
  memset(b, 'P', size);
  memset(b + 8, 'C', size - 8);
  if (text != NULL)
    memcpy(b, text, strlen(text) + 1);
}

/* Does B read as WANT (with its NUL), and keep its poison and canary after? */
static hts_boolean st_buftry_is(const char *b, size_t size, const char *want) {
  const size_t n = strlen(want) + 1;
  size_t i;

  if (memcmp(b, want, n) != 0)
    return HTS_FALSE;
  for (i = n; i < size; i++) {
    if (b[i] != (i < 8 ? 'P' : 'C'))
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* buftry: hts_buf_try_cpy and hts_buf_try_cat copy whole or refuse. */
static int st_buftry(httrackp *opt, int argc, char **argv) {
  char r[12]; /* an 8-byte buffer, then a 4-byte canary */
  const hts_buf b = HTS_BUF_N(r, 8);
  int bad = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  /* try_cpy: an exact fit, one over, an empty S, then sizes 1 and 0 */
  st_buftry_reset(r, sizeof(r), NULL);
  bad |=
      !hts_buf_try_cpy(b, "1234567") || !st_buftry_is(r, sizeof(r), "1234567");
  st_buftry_reset(r, sizeof(r), NULL);
  bad |= hts_buf_try_cpy(b, "12345678") || !st_buftry_is(r, sizeof(r), "");
  st_buftry_reset(r, sizeof(r), NULL);
  bad |= !hts_buf_try_cpy(b, "") || !st_buftry_is(r, sizeof(r), "");
  st_buftry_reset(r, sizeof(r), NULL);
  bad |=
      !hts_buf_try_cpy(hts_buf_at(r, 1), "") || !st_buftry_is(r, sizeof(r), "");
  st_buftry_reset(r, sizeof(r), NULL);
  bad |=
      hts_buf_try_cpy(hts_buf_at(r, 1), "a") || !st_buftry_is(r, sizeof(r), "");
  st_buftry_reset(r, sizeof(r), NULL);
  bad |= hts_buf_try_cpy(hts_buf_at(r, 0), "") || r[0] != 'P';
  bad |= hts_buf_try_cpy(hts_buf_none(), "");
  /* try_cat: an exact fit, one over, an empty S, a full B, sizes 1 and 0 */
  st_buftry_reset(r, sizeof(r), "abc");
  bad |= !hts_buf_try_cat(b, "defg") || !st_buftry_is(r, sizeof(r), "abcdefg");
  st_buftry_reset(r, sizeof(r), "abc");
  bad |= hts_buf_try_cat(b, "defgh") || !st_buftry_is(r, sizeof(r), "abc");
  st_buftry_reset(r, sizeof(r), "abc");
  bad |= !hts_buf_try_cat(b, "") || !st_buftry_is(r, sizeof(r), "abc");
  st_buftry_reset(r, sizeof(r), "1234567");
  bad |= hts_buf_try_cat(b, "x") || !st_buftry_is(r, sizeof(r), "1234567");
  bad |= !hts_buf_try_cat(b, "") || !st_buftry_is(r, sizeof(r), "1234567");
  st_buftry_reset(r, sizeof(r), "");
  bad |=
      !hts_buf_try_cat(hts_buf_at(r, 1), "") || !st_buftry_is(r, sizeof(r), "");
  bad |=
      hts_buf_try_cat(hts_buf_at(r, 1), "a") || !st_buftry_is(r, sizeof(r), "");
  st_buftry_reset(r, sizeof(r), NULL);
  bad |= hts_buf_try_cat(hts_buf_at(r, 0), "") || r[0] != 'P';
  bad |= hts_buf_try_cat(hts_buf_none(), "");
  /* a B with no NUL is already over, so even "" is refused */
  bad |= hts_buf_try_cat(b, "") || r[7] != 'P' || r[8] != 'C';
  printf(bad ? "buftry: FAILED\n" : "buftry: OK\n");
  return bad;
}

/* Print what a span primitive reads as [bytes], for next|nextsep|nextin|split C
   TEXT, param C TEXT, trim L R TEXT, copy SIZE TEXT, or
   header|headersplit TEXT. */
static int st_span(httrackp *opt, int argc, char **argv) {
  String out = STRING_EMPTY;
  hts_span s, a, b;
  int ret = 0;

  if (argc < 2 || (strncmp(argv[0], "header", 6) != 0 && argc < 3) ||
      (strcmp(argv[0], "trim") == 0 && argc < 4)) {
    fprintf(stderr, "span: bad arguments\n");
    return 1;
  }
  s = hts_span_of(argv[argc - 1]);
  if (strcmp(argv[0], "next") == 0) {
    const char *const end = s.p + s.len;

    while (hts_span_next_in(&s, argv[1][0], &a)) {
      StringAddchar(out, '[');
      StringCatSpan(&out, a);
      StringAddchar(out, ']');
    }
    if (s.p != end)
      StringCat(out, " BADEND");
  } else if (strcmp(argv[0], "nextsep") == 0) {
    /* Each field shows with the separator it ended on. */
    while (hts_span_next_in(&s, argv[1][0], &a)) {
      StringAddchar(out, '[');
      span_add_visible(&out, hts_span_between(a.p, s.p));
      StringAddchar(out, ']');
    }
  } else if (strcmp(argv[0], "nextin") == 0) {
    /* Each field shows with what is left after it. */
    while (hts_span_next_in(&s, argv[1][0], &a)) {
      StringAddchar(out, '[');
      span_add_visible(&out, a);
      StringAddchar(out, '|');
      span_add_visible(&out, s);
      StringAddchar(out, ']');
    }
  } else if (strcmp(argv[0], "split") == 0) {
    if (hts_span_split(s, argv[1][0], &a, &b)) {
      StringAddchar(out, '[');
      StringCatSpan(&out, a);
      StringAddchar(out, '|');
      StringCatSpan(&out, b);
      StringAddchar(out, ']');
    } else {
      StringCat(out, "none");
    }
  } else if (strcmp(argv[0], "param") == 0) {
    /* Each field shows as [name|value], or [name] with no value. A "hex:" text
       keeps its CRs, which Windows text-mode stdin folds. */
    char text[256];
    const size_t n = st_decode_body(argv[2], HTS_BUF(text));

    if (n + 1 >= sizeof(text)) {
      fprintf(stderr, "span: param takes a text below 255 bytes\n");
      StringFree(out);
      return 1;
    }
    for (s = hts_span_at(text, n); hts_param_next(&s, argv[1][0], &a, &b);) {
      StringAddchar(out, '[');
      span_add_visible(&out, a);
      if (hts_span_present(b)) {
        StringAddchar(out, '|');
        span_add_visible(&out, b);
      }
      StringAddchar(out, ']');
    }
    if (s.p != text + n)
      StringCat(out, " BADEND");
  } else if (strcmp(argv[0], "header") == 0) {
    /* Each line shows as [line|name|value], then what stopped the walk. A
       "hex:" text keeps its CRLFs, which Windows text-mode stdin folds. */
    char text[256];
    hts_header_field f;

    s = hts_span_at(text, st_decode_body(argv[argc - 1], HTS_BUF(text)));

    while (hts_header_next(&s, &f)) {
      StringAddchar(out, '[');
      span_add_visible(&out, f.line);
      StringAddchar(out, '|');
      span_add_visible(&out, f.name);
      StringAddchar(out, '|');
      span_add_visible(&out, f.value);
      StringAddchar(out, ']');
    }
    StringCat(out, " rest=");
    span_add_visible(&out, s);
  } else if (strcmp(argv[0], "headersplit") == 0) {
    hts_header_split(s, &a, &b);
    StringAddchar(out, '[');
    span_add_visible(&out, a);
    StringAddchar(out, '|');
    span_add_visible(&out, b);
    StringAddchar(out, ']');
  } else if (strcmp(argv[0], "trim") == 0) {
    a = hts_span_trim(s, argv[1], argv[2]);
    StringAddchar(out, '[');
    StringCatSpan(&out, a);
    StringAddchar(out, ']');
  } else if (strcmp(argv[0], "copy") == 0) {
    LLint size;
    char dst[64];
    hts_boolean fit;

    if (!hts_parse_llint(argv[1], NULL, 0, (LLint) sizeof(dst) - 1, &size)) {
      fprintf(stderr, "span: size must be below %d\n", (int) sizeof(dst));
      StringFree(out);
      return 1;
    }
    memset(dst, '#', sizeof(dst));
    dst[sizeof(dst) - 1] = '\0';
    fit = hts_span_copy(s, dst, (size_t) size);
    StringCat(out, fit ? "fit [" : "clipped [");
    /* the '#' past the terminator shows nothing more was written */
    StringMemcat(out, dst,
                 (size_t) size < sizeof(dst) - 1 ? (size_t) size + 1
                                                 : sizeof(dst) - 1);
    StringAddchar(out, ']');
  } else {
    fprintf(stderr, "span: unknown mode %s\n", argv[0]);
    ret = 1;
  }
  if (ret == 0) {
    const char *p;

    /* a NUL from copy shows as '0' */
    for (p = StringBuff(out);
         StringLength(out) != 0 && p < StringBuff(out) + StringLength(out); p++)
      putchar(*p != '\0' ? *p : '0');
    putchar('\n');
  }
  StringFree(out);
  return ret;
}

/* Check the span comparisons and skip on spans that hold NULs. */
static int st_spancmp(httrackp *opt, int argc, char **argv) {
  enum { EQ, EQ_CI, STARTS, STARTS_CI, ENDS, ENDS_CI };

  static const char *const names[] = {"eq",          "eq_ci",
                                      "starts_with", "starts_with_ci",
                                      "ends_with",   "ends_with_ci"};

  /* &"abc"[1] catches an ends_with() that reads before S */
  static const struct {
    int fn;
    const char *a;
    size_t alen;
    const char *b;
    size_t blen;
    hts_boolean want;
  } cases[] = {
      {EQ, "", 0, "", 0, HTS_TRUE},
      {EQ, NULL, 0, "", 0, HTS_TRUE},
      {EQ, "", 0, "a", 1, HTS_FALSE},
      {EQ, "a", 1, "", 0, HTS_FALSE},
      {EQ, "*", 1, "*", 1, HTS_TRUE},
      {EQ, "**", 1, "*", 1, HTS_TRUE},
      {EQ, "**", 2, "*", 1, HTS_FALSE},
      {EQ, "a\0b", 3, "a", 1, HTS_FALSE},
      {EQ, "a\0b", 3, "a\0b", 3, HTS_TRUE},
      {EQ, "a\0b", 3, "a\0c", 3, HTS_FALSE},
      {EQ, "ab", 1, "ab", 2, HTS_FALSE},
      {EQ, "ab", 2, "abc", 2, HTS_TRUE},
      {EQ, "ab", 2, "aB", 2, HTS_FALSE},
      {EQ_CI, "", 0, "", 0, HTS_TRUE},
      {EQ_CI, "aBc", 3, "AbC", 3, HTS_TRUE},
      {EQ_CI, "aBc", 2, "AbC", 3, HTS_FALSE},
      {EQ_CI, "aBc", 3, "AbC", 2, HTS_FALSE},
      {EQ_CI, "a\0b", 3, "a", 1, HTS_FALSE},
      {EQ_CI, "a\0b", 3, "A\0B", 3, HTS_TRUE},
      {EQ_CI, "a\0b", 3, "a\0c", 3, HTS_FALSE},
      {EQ_CI, "[", 1, "{", 1, HTS_FALSE},
      {EQ_CI, "@", 1, "`", 1, HTS_FALSE},
      {EQ_CI, "\xc9", 1, "\xe9", 1, HTS_FALSE},
      {EQ_CI, "\xe9", 1, "\xe9", 1, HTS_TRUE},
      {STARTS, "", 0, "", 0, HTS_TRUE},
      {STARTS, NULL, 0, "", 0, HTS_TRUE},
      {STARTS, "", 0, "a", 1, HTS_FALSE},
      {STARTS, "abc", 3, "ab", 2, HTS_TRUE},
      {STARTS, "ab", 2, "", 0, HTS_TRUE},
      {STARTS, "abc", 1, "ab", 2, HTS_FALSE},
      {STARTS, "ab", 2, "ab", 2, HTS_TRUE},
      {STARTS, "a\0b", 3, "a", 1, HTS_TRUE},
      {STARTS, "a\0b", 3, "a\0", 2, HTS_TRUE},
      {STARTS, "a\0b", 3, "a\0c", 3, HTS_FALSE},
      {STARTS, "\0ab", 3, "ab", 2, HTS_FALSE},
      {STARTS, "Abc", 3, "ab", 2, HTS_FALSE},
      {STARTS_CI, "ABc", 3, "ab", 2, HTS_TRUE},
      {STARTS_CI, "AB", 1, "ab", 2, HTS_FALSE},
      {STARTS_CI, "\0ab", 3, "ab", 2, HTS_FALSE},
      {STARTS_CI, "a\0B", 3, "a\0b", 3, HTS_TRUE},
      {STARTS_CI, "a\0b", 3, "a\0c", 3, HTS_FALSE},
      {STARTS_CI, "ab", 2, "", 0, HTS_TRUE},
      {STARTS_CI, "[x", 2, "{", 1, HTS_FALSE},
      {STARTS_CI, "\xc9x", 2, "\xe9", 1, HTS_FALSE},
      {ENDS, "", 0, "", 0, HTS_TRUE},
      {ENDS, NULL, 0, "", 0, HTS_TRUE},
      {ENDS, "a", 1, "ab", 2, HTS_FALSE},
      {ENDS, &"abc"[1], 2, "abc", 3, HTS_FALSE},
      {ENDS, "abc", 3, "bc", 2, HTS_TRUE},
      {ENDS, "ab", 2, "", 0, HTS_TRUE},
      {ENDS, "abc", 2, "bc", 2, HTS_FALSE},
      {ENDS, "abc", 2, "ab", 2, HTS_TRUE},
      {ENDS, "b\0a", 3, "a", 1, HTS_TRUE},
      {ENDS, "b\0a", 3, "\0a", 2, HTS_TRUE},
      {ENDS, "ab\0", 3, "b", 1, HTS_FALSE},
      {ENDS, "line\r", 5, "\r", 1, HTS_TRUE},
      {ENDS, "abC", 3, "bc", 2, HTS_FALSE},
      {ENDS_CI, "aBC", 3, "bc", 2, HTS_TRUE},
      {ENDS_CI, "aBc", 3, "AbC", 3, HTS_TRUE},
      {ENDS_CI, "aBC", 2, "bc", 2, HTS_FALSE},
      {ENDS_CI, &"ABC"[1], 2, "abc", 3, HTS_FALSE},
      {ENDS_CI, "ab\0", 3, "b", 1, HTS_FALSE},
      {ENDS_CI, "a\0b", 3, "a\0c", 3, HTS_FALSE},
      {ENDS_CI, "ab", 2, "", 0, HTS_TRUE},
      {ENDS_CI, "x[", 2, "{", 1, HTS_FALSE},
      {ENDS_CI, "x\xc9", 2, "\xe9", 1, HTS_FALSE},
      {ENDS_CI, "c", 1, "bc", 2, HTS_FALSE},
  };

  /* {offset into "ab\0cd", length, skip, offset and length left} */
  static const size_t skips[][5] = {
      {0, 5, 0, 0, 5}, {0, 5, 2, 2, 3}, {0, 5, 3, 3, 2}, {0, 5, 5, 5, 0},
      {0, 5, 6, 5, 0}, {1, 2, 9, 3, 0}, {0, 0, 1, 0, 0}};
  static const char skipped[] = "ab\0cd";
  size_t i, failures = 0, spans_checked = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const hts_span a = hts_span_at(cases[i].a, cases[i].alen);
    const hts_span b = hts_span_at(cases[i].b, cases[i].blen);
    hts_boolean got;

    switch (cases[i].fn) {
    case EQ:
      got = hts_span_eq(a, b);
      break;
    case EQ_CI:
      got = hts_span_eq_ci(a, b);
      break;
    case STARTS:
      got = hts_span_starts_with(a, b);
      break;
    case STARTS_CI:
      got = hts_span_starts_with_ci(a, b);
      break;
    case ENDS:
      got = hts_span_ends_with(a, b);
      break;
    default:
      got = hts_span_ends_with_ci(a, b);
      break;
    }
    if (got != cases[i].want) {
      printf("spancmp: case %d: %s gave %d\n", (int) i, names[cases[i].fn],
             (int) got);
      failures++;
    }
  }
  for (i = 0; i < sizeof(skips) / sizeof(skips[0]); i++) {
    const hts_span s = hts_span_skip(
        hts_span_at(skipped + skips[i][0], skips[i][1]), skips[i][2]);

    if (s.p != skipped + skips[i][3] || s.len != skips[i][4]) {
      printf("spancmp: skip %d gave %d+%d\n", (int) i, (int) (s.p - skipped),
             (int) s.len);
      failures++;
    }
  }
  {
    static const char one[] = "x";
    const hts_span spans[] = {hts_span_at(NULL, 0), hts_span_at(one, 0),
                              hts_span_at(one, 1), hts_span_of(NULL)};
    const hts_boolean empty[] = {HTS_TRUE, HTS_TRUE, HTS_FALSE, HTS_TRUE};
    const hts_boolean present[] = {HTS_FALSE, HTS_TRUE, HTS_TRUE, HTS_TRUE};

    for (i = 0; i < sizeof(spans) / sizeof(spans[0]); i++, spans_checked++) {
      if (hts_span_empty(spans[i]) != empty[i] ||
          hts_span_present(spans[i]) != present[i]) {
        printf("spancmp: span %d gave empty %d present %d\n", (int) i,
               (int) hts_span_empty(spans[i]),
               (int) hts_span_present(spans[i]));
        failures++;
      }
    }
  }
  printf("spancmp: %d cases, %d failures\n",
         (int) (sizeof(cases) / sizeof(cases[0]) +
                sizeof(skips) / sizeof(skips[0]) + spans_checked),
         (int) failures);
  if (failures == 0)
    printf("spancmp: OK\n");
  return failures != 0;
}

/* Check hts_span_index: the first match wins, and _ci folds only A-Z. */
static int st_spanindex(httrackp *opt, int argc, char **argv) {
  static const char *const words[] = {"ab", "Ab", "", "abc", NULL};
  static const char *const high[] = {"{", "\xe9", NULL};
  static const char *const none[] = {NULL};

  static const struct {
    const char *const *words;
    const char *s;
    size_t len;
    hts_boolean ci;
    int want;
  } cases[] = {
      {words, "ab", 2, HTS_FALSE, 0},   {words, "Ab", 2, HTS_FALSE, 1},
      {words, "AB", 2, HTS_FALSE, -1},  {words, "AB", 2, HTS_TRUE, 0},
      {words, NULL, 0, HTS_FALSE, 2},   {words, "x", 0, HTS_TRUE, 2},
      {words, "a", 1, HTS_TRUE, -1},    {words, "abcd", 4, HTS_FALSE, -1},
      {words, "abcd", 3, HTS_FALSE, 3}, {words, "ab\0", 3, HTS_FALSE, -1},
      {words, "ABC", 3, HTS_TRUE, 3},   {high, "[", 1, HTS_TRUE, -1},
      {high, "\xc9", 1, HTS_TRUE, -1},  {high, "\xe9", 1, HTS_TRUE, 1},
      {none, "", 0, HTS_FALSE, -1},     {none, "a", 1, HTS_TRUE, -1},
  };

  size_t i, failures = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const hts_span s = hts_span_at(cases[i].s, cases[i].len);
    const int got = cases[i].ci ? hts_span_index_ci(s, cases[i].words)
                                : hts_span_index(s, cases[i].words);

    if (got != cases[i].want) {
      printf("spanindex: case %d gave %d\n", (int) i, got);
      failures++;
    }
  }
  {
    unsigned int map[256];

    map_characters(hts_span_at("\0\xff\xff", 3), map);
    assertf(map[0] == 1 && map[255] == 2);
  }
  printf("spanindex: %d cases, %d failures\n",
         (int) (sizeof(cases) / sizeof(cases[0])), (int) failures);
  if (failures == 0)
    printf("spanindex: OK\n");
  return failures != 0;
}

/* Check hts_span_list_has on comma lists. */
static int st_spanlist(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *list;
    hts_boolean has; // does the list hold "chunked"?
  } cases[] = {
      {"chunked", HTS_TRUE},
      {"gzip, chunked", HTS_TRUE},
      {"  Chunked\t", HTS_TRUE},
      {"chunked, gzip", HTS_TRUE},
      {"gzip,chunked,", HTS_TRUE},
      {"gzip ,  ,", HTS_FALSE},
      {"xchunked, chunkedx", HTS_FALSE},
      {"chunk ed", HTS_FALSE},
      {"\"chunked\"", HTS_FALSE},
      {"", HTS_FALSE},
      {" , \t,", HTS_FALSE},
  };

  size_t i, failures = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    if (hts_span_list_has(hts_span_of(cases[i].list), ',',
                          hts_span_of("chunked")) != cases[i].has) {
      printf("spanlist: case %d failed\n", (int) i);
      failures++;
    }
  }
  // An empty token matches no item, even an empty one.
  if (hts_span_list_has(hts_span_of("a,,b"), ',', hts_span_of(""))) {
    printf("spanlist: an empty item matched\n");
    failures++;
  }
  printf("spanlist: %d cases, %d failures\n",
         (int) (sizeof(cases) / sizeof(cases[0])), (int) failures);
  if (failures == 0)
    printf("spanlist: OK\n");
  return failures != 0;
}

/* Check the C-string case-insensitive names, empty strings included. */
static int st_cinames(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *a, *b;
    hts_boolean eq, starts; /* hts_streq_ci(a, b), hts_starts_with_ci(a, b) */
  } cases[] = {
      {"", "", HTS_TRUE, HTS_TRUE},
      {"a", "", HTS_FALSE, HTS_TRUE},
      {"", "a", HTS_FALSE, HTS_FALSE},
      {"get /", "GET ", HTS_FALSE, HTS_TRUE},
      {"ge", "get ", HTS_FALSE, HTS_FALSE},
      {"Host:", "host:", HTS_TRUE, HTS_TRUE},
      {"ab", "abc", HTS_FALSE, HTS_FALSE},
      {"abc", "abd", HTS_FALSE, HTS_FALSE},
      {"[", "{", HTS_FALSE, HTS_FALSE},
      {"@x", "`", HTS_FALSE, HTS_FALSE},
      {"\xc9", "\xe9", HTS_FALSE, HTS_FALSE},
      {"x\xe9y", "X\xe9", HTS_FALSE, HTS_TRUE},
      {"\xe9", "\xe9", HTS_TRUE, HTS_TRUE},
  };

  size_t i, failures = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const size_t alen = strlen(cases[i].a);
    /* an exact-size copy, so ASan sees a read past the subject */
    char *a = malloct(alen + 1);
    const char *rest;
    hts_boolean skipped;
    int bad;

    assertf(a != NULL);
    memcpy(a, cases[i].a, alen + 1);
    rest = a;
    skipped = hts_skip_prefix_ci(&rest, cases[i].b);
    bad = hts_streq_ci(a, cases[i].b) != cases[i].eq ||
          hts_starts_with_ci(a, cases[i].b) != cases[i].starts ||
          skipped != cases[i].starts ||
          rest != (skipped ? a + strlen(cases[i].b) : a);
    if (bad) {
      printf("cinames: FAIL case %u (\"%s\", \"%s\")\n", (unsigned) i,
             cases[i].a, cases[i].b);
      failures++;
    }
    freet(a);
  }
  printf("cinames: %u cases, %u failures\n",
         (unsigned) (sizeof(cases) / sizeof(cases[0])), (unsigned) failures);
  if (failures == 0)
    printf("cinames: OK\n");
  return failures != 0;
}

/* Check that hts_path_join() puts one '/' between two parts and refuses,
   leaving an empty string, any path that does not fit. */
static int st_pathjoin(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *dir, *name;
    size_t size;
    const char *want; /* NULL: does not fit */
  } cases[] = {
      {"a/", "b", 8, "a/b"},
      {"a", "b", 8, "a/b"},
      {"a", "/b", 8, "a/b"},
      {"a/", "/b", 8, "a//b"},
      {"", "b", 8, "b"},
      {"a", "", 8, "a"},
      {"a/", "", 8, "a/"},
      {"", "", 1, ""},
      {"ab", "cd", 6, "ab/cd"},
      {"ab", "cd", 5, NULL},
      {"ab/", "cd", 6, "ab/cd"},
      {"ab/", "cd", 5, NULL},
      {"abcd", "", 5, "abcd"},
      {"abcd", "e", 5, NULL},
      {"abcde", "", 5, NULL},
      {"abcdef", "x", 4, NULL},
      {"a", "bcdefg", 4, NULL},
      {"a", "b", 0, NULL},
      {NULL, "b", 8, "b"},
      {"a", NULL, 8, "a"},
      {NULL, NULL, 1, ""},
      {"", "/b", 8, "/b"},
      /* '\\' separates only on DOS-style platforms */
      {"a\\", "b", 8, HTS_DOSNAME ? "a\\b" : "a\\/b"},
      {"a", "\\b", 8, HTS_DOSNAME ? "a\\b" : "a/\\b"},
  };

  static const struct {
    const char *dir, *name;
    const char *want, *dos; /* want NULL: does not fit in 16 bytes */
  } native[] = {
      {"a/b", "c", "a/b/c", "a\\b\\c"},
      {"a/", "/c", "a//c", "a\\\\c"},
      {"", "a/b", "a/b", "a\\b"},
      {"abcdefgh", "ijklmnop", NULL, NULL},
  };

  size_t i, failures = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    /* poisoned, with a canary just past the size the join is given */
    char buf[16];
    const size_t size = cases[i].size;
    hts_boolean fit;

    memset(buf, 'Q', sizeof(buf));
    fit = hts_path_join(hts_buf_at(buf, size), cases[i].dir, cases[i].name);
    if (fit != (cases[i].want != NULL) || buf[size] != 'Q' ||
        (size != 0 && strcmp(buf, fit ? cases[i].want : "") != 0)) {
      printf("pathjoin: FAIL case %u (\"%s\", \"%s\", %u)\n", (unsigned) i,
             cases[i].dir != NULL ? cases[i].dir : "(null)",
             cases[i].name != NULL ? cases[i].name : "(null)", (unsigned) size);
      failures++;
    }
  }
  /* the native form converts every '/', the inserted one included */
  for (i = 0; i < sizeof(native) / sizeof(native[0]); i++) {
    char buf[16];
    const hts_boolean fit =
        hts_fpath_join(HTS_BUF(buf), native[i].dir, native[i].name);
    const char *const want = native[i].want == NULL ? ""
                             : HTS_DOSNAME          ? native[i].dos
                                                    : native[i].want;

    if (fit != (native[i].want != NULL) || strcmp(buf, want) != 0) {
      printf("pathjoin: FAIL native case %u (\"%s\", \"%s\")\n", (unsigned) i,
             native[i].dir, native[i].name);
      failures++;
    }
  }
  printf("pathjoin: %u cases, %u failures\n",
         (unsigned) (sizeof(cases) / sizeof(cases[0]) +
                     sizeof(native) / sizeof(native[0])),
         (unsigned) failures);
  if (failures == 0)
    printf("pathjoin: OK\n");
  return failures != 0;
}

/* Check the span finders on an empty span, a match at either end and none. */
static int st_spanfind(httrackp *opt, int argc, char **argv) {
  static const struct {
    char fn; /* f find, a find_any, t take_until, < first, > last */
    const char *s;
    size_t len;
    const char *arg; /* the byte to find is arg[0] */
    long want;       /* an index, a byte, or -1 */
  } cases[] = {
      {'f', NULL, 0, "a", 0},       {'f', "abc", 3, "a", 0},
      {'f', "abc", 3, "c", 2},      {'f', "abc", 3, "x", 3},
      {'f', "abc", 2, "c", 2},      {'f', "a\0b", 3, "", 1},
      {'f', "aba", 3, "a", 0},      {'a', NULL, 0, "a", 0},
      {'a', "abc", 3, "xa", 0},     {'a', "abc", 3, "c", 2},
      {'a', "abc", 3, "xy", 3},     {'a', "a\0b", 3, "b", 2},
      {'a', "a\0b", 3, "", 3},      {'a', "abc", 2, "c", 2},
      {'t', NULL, 0, ";", 0},       {'t', "ab;c", 4, ";", 2},
      {'t', ";a", 2, ";", 0},       {'t', "ab", 2, ";", 2},
      {'<', NULL, 0, "", -1},       {'<', "ab", 2, "", 'a'},
      {'<', "\xff", 1, "", 0xff},   {'<', "\0", 1, "", 0},
      {'>', NULL, 0, "", -1},       {'>', "ab", 2, "", 'b'},
      {'>', "ab\xe9", 3, "", 0xe9}, {'>', "ab", 1, "", 'a'},
  };

  size_t i, failures = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    /* an exact-size copy, so ASan sees a read past the span */
    char *copy = cases[i].s != NULL ? malloct(cases[i].len) : NULL;
    hts_span s, rest;
    long got;

    assertf(cases[i].s == NULL || copy != NULL);
    if (copy != NULL)
      memcpy(copy, cases[i].s, cases[i].len);
    s = rest = hts_span_at(copy, cases[i].len);

    switch (cases[i].fn) {
    case 'f':
      got = (long) hts_span_find(s, cases[i].arg[0]);
      break;
    case 'a':
      got = (long) hts_span_find_any(s, cases[i].arg);
      break;
    case 't':
      got = (long) hts_span_take_until(&rest, cases[i].arg).len;
      /* the rest starts at the byte that stopped the take */
      if (rest.len != s.len - (size_t) got ||
          (s.p != NULL ? rest.p != s.p + got : rest.p != NULL))
        got = -2;
      break;
    case '<':
      got = hts_span_first(s);
      break;
    default:
      got = hts_span_last(s);
      break;
    }
    if (got != cases[i].want) {
      printf("spanfind: case %d gave %ld\n", (int) i, got);
      failures++;
    }
    freet(copy);
  }
  printf("spanfind: %d cases, %d failures\n",
         (int) (sizeof(cases) / sizeof(cases[0])), (int) failures);
  if (failures == 0)
    printf("spanfind: OK\n");
  return failures != 0;
}

/* Feed each line of a file to treathead_opt() the way the response loop does,
   and print what it read. A "%%" line starts a new response. */
static int st_headerparse(httrackp *opt, int argc, char **argv) {
  static t_cookie jar;
  char location[HTS_LOCATION_SIZE];
  size_t len;
  char *data;
  const char *p, *end;
  int record = 0;

  if (argc < 1 || (data = st_slurp(argv[0], &len)) == NULL) {
    fprintf(stderr, "headerparse: cannot read the corpus\n");
    return 1;
  }
  p = data;
  end = data + len;
  while (p < end) {
    htsblk r;
    char rcvd[2048];
    int offset;

    memset(&r, 0, sizeof(r));
    r.totalsize = -1;
    r.retry_after = -1;
    r.location = location;
    location[0] = '\0';
    jar.max_len = sizeof(jar.data);
    jar.data[0] = '\0';
    for (; p < end; p += offset) {
      const hts_boolean cut = binput_line(p, end, HTS_BUF(rcvd), &offset);

      if (strcmp(rcvd, "%%") == 0) {
        p += offset;
        break;
      }
      if (!cut && strnotempty(rcvd))
        treathead_opt(opt, &jar, "www.example.com", "/dir/page.html", &r, rcvd);
    }
    printf("#%d size=" LLintP " empty=%d chunk=%d keep=%d/%d/%d trailers=%d"
           " compressed=%d te=%d range=" LLintP "-" LLintP "/" LLintP
           " retry=%d\n",
           record++, r.totalsize, r.empty, r.is_chunk, r.keep_alive,
           r.keep_alive_max, r.keep_alive_t, r.keep_alive_trailers,
           r.compressed, r.transfer_coding, r.crange_start, r.crange_end,
           r.crange, r.retry_after);
    printf(" type=[%s] charset=[%s] encoding=[%s] cdispo=[%s]\n", r.contenttype,
           r.charset, r.contentencoding, r.cdispo);
    printf(" lastmod=[%s] etag=[%s] location=[%s]\n", r.lastmodified, r.etag,
           location);
    printf(" jar=[%s]\n", jar.data);
  }
  freet(data);
  return 0;
}

/* ------------------------------------------------------------ */
/* Registry: this module's tests, in the order -#test lists them. */
/* ------------------------------------------------------------ */

static int st_pathcontained(httrackp *opt, int argc, char **argv) {
  /* A ".." component escapes, but ".." inside a name does not. */
  static const char *const escaping[] = {
      "..",       "../x",      "a/../b", "a/..",    "/..", "..\\x",
      "a\\..\\b", "x/../../y", "./../x", "a//../b", NULL};
  static const char *const contained[] = {"a..b",  "..a",   "a..",    "...",
                                          "a/b.c", "a/...", "a/b..c", ".",
                                          "",      "a/./b", NULL};
  /* hts_path_is_relative_contained() also refuses a name carrying its own
     root, which url_savename() leans on to keep a hook inside the mirror. */
  static const char *const rooted[] = {
      "/x", "\\x", "\\\\srv\\share", "C:\\x", "c:rel", "z:/x", NULL};
  static const char *const relative[] = {"x", "a/b", "a..b", "c_/x", "", NULL};
  int failures = 0;
  size_t i;

  for (i = 0; escaping[i] != NULL; i++) {
    if (hts_path_is_contained(escaping[i])) {
      printf("pathcontained: '%s' was accepted\n", escaping[i]);
      failures++;
    }
  }
  for (i = 0; contained[i] != NULL; i++) {
    if (!hts_path_is_contained(contained[i])) {
      printf("pathcontained: '%s' was refused\n", contained[i]);
      failures++;
    }
  }
  for (i = 0; escaping[i] != NULL; i++) {
    if (hts_path_is_relative_contained(escaping[i])) {
      printf("pathcontained: relative '%s' was accepted\n", escaping[i]);
      failures++;
    }
  }
  for (i = 0; rooted[i] != NULL; i++) {
    if (hts_path_is_relative_contained(rooted[i])) {
      printf("pathcontained: rooted '%s' was accepted\n", rooted[i]);
      failures++;
    }
  }
  for (i = 0; relative[i] != NULL; i++) {
    if (!hts_path_is_relative_contained(relative[i])) {
      printf("pathcontained: relative '%s' was refused\n", relative[i]);
      failures++;
    }
  }
  if (failures == 0)
    printf("pathcontained: OK\n");
  return failures != 0;
}

/* Undo make_content_id()'s escaping; 0 on a byte it never emits. */
static int cid_unescape(const char *cid, hts_buf dest) {
  size_t j = 0;

  for (; *cid != '\0'; cid++) {
    if (j + 1 >= dest.size)
      return 0;
    if (*cid == '-') {
      const int c = hts_ehex(cid + 1);

      if (c < 0)
        return 0;
      dest.p[j++] = (char) c;
      cid += 2;
    } else if (hts_isalnum((unsigned char) *cid)) {
      dest.p[j++] = *cid;
    } else {
      return 0;
    }
  }
  dest.p[j] = '\0';
  return 1;
}

/* A plug-in hook that forwards to prev, which the defaults always fill. */
static int chain_hits = 0;

static void chain_hit(void) { chain_hits++; }

#define CHAIN_PREV(CARG, NAME)                                                 \
  (chain_hit(), assertf(CALLBACKARG_PREV_FUN(CARG, NAME) != NULL),             \
   CALLBACKARG_PREV_FUN(CARG, NAME))
#define CHAIN_PCARG CALLBACKARG_PREV_CARG(carg)

static void __cdecl cp_init(t_hts_callbackarg *carg) {
  CHAIN_PREV(carg, init)(CHAIN_PCARG);
}

static void __cdecl cp_uninit(t_hts_callbackarg *carg) {
  CHAIN_PREV(carg, uninit)(CHAIN_PCARG);
}

static int __cdecl cp_start(t_hts_callbackarg *carg, httrackp *opt) {
  return CHAIN_PREV(carg, start)(CHAIN_PCARG, opt);
}

static int __cdecl cp_end(t_hts_callbackarg *carg, httrackp *opt) {
  return CHAIN_PREV(carg, end)(CHAIN_PCARG, opt);
}

static int __cdecl cp_chopt(t_hts_callbackarg *carg, httrackp *opt) {
  return CHAIN_PREV(carg, chopt)(CHAIN_PCARG, opt);
}

static int __cdecl cp_preprocess(t_hts_callbackarg *carg, httrackp *opt,
                                 char **html, int *len, const char *adr,
                                 const char *fil) {
  return CHAIN_PREV(carg, preprocess)(CHAIN_PCARG, opt, html, len, adr, fil);
}

static int __cdecl cp_postprocess(t_hts_callbackarg *carg, httrackp *opt,
                                  char **html, int *len, const char *adr,
                                  const char *fil) {
  return CHAIN_PREV(carg, postprocess)(CHAIN_PCARG, opt, html, len, adr, fil);
}

static int __cdecl cp_check_html(t_hts_callbackarg *carg, httrackp *opt,
                                 char *html, int len, const char *adr,
                                 const char *fil) {
  return CHAIN_PREV(carg, check_html)(CHAIN_PCARG, opt, html, len, adr, fil);
}

static const char *__cdecl cp_query(t_hts_callbackarg *carg, httrackp *opt,
                                    const char *question) {
  return CHAIN_PREV(carg, query)(CHAIN_PCARG, opt, question);
}

static const char *__cdecl cp_query2(t_hts_callbackarg *carg, httrackp *opt,
                                     const char *question) {
  return CHAIN_PREV(carg, query2)(CHAIN_PCARG, opt, question);
}

static const char *__cdecl cp_query3(t_hts_callbackarg *carg, httrackp *opt,
                                     const char *question) {
  return CHAIN_PREV(carg, query3)(CHAIN_PCARG, opt, question);
}

static int __cdecl cp_loop(t_hts_callbackarg *carg, httrackp *opt,
                           lien_back *back, int back_max, int back_index,
                           int lien_tot, int lien_ntot, int stat_time,
                           hts_stat_struct *stats) {
  return CHAIN_PREV(carg, loop)(CHAIN_PCARG, opt, back, back_max, back_index,
                                lien_tot, lien_ntot, stat_time, stats);
}

static void __cdecl cp_pause(t_hts_callbackarg *carg, httrackp *opt,
                             const char *lockfile) {
  CHAIN_PREV(carg, pause)(CHAIN_PCARG, opt, lockfile);
}

static int __cdecl cp_check_link(t_hts_callbackarg *carg, httrackp *opt,
                                 const char *adr, const char *fil, int status) {
  return CHAIN_PREV(carg, check_link)(CHAIN_PCARG, opt, adr, fil, status);
}

static int __cdecl cp_check_mime(t_hts_callbackarg *carg, httrackp *opt,
                                 const char *adr, const char *fil,
                                 const char *mime, int status) {
  return CHAIN_PREV(carg, check_mime)(CHAIN_PCARG, opt, adr, fil, mime, status);
}

static void __cdecl cp_filesave(t_hts_callbackarg *carg, httrackp *opt,
                                const char *file) {
  CHAIN_PREV(carg, filesave)(CHAIN_PCARG, opt, file);
}

static void __cdecl cp_filesave2(t_hts_callbackarg *carg, httrackp *opt,
                                 const char *adr, const char *fil,
                                 const char *sav, int is_new, int is_modified,
                                 int not_updated) {
  CHAIN_PREV(carg, filesave2)(CHAIN_PCARG, opt, adr, fil, sav, is_new,
                              is_modified, not_updated);
}

static int __cdecl cp_linkdetected(t_hts_callbackarg *carg, httrackp *opt,
                                   char *link) {
  return CHAIN_PREV(carg, linkdetected)(CHAIN_PCARG, opt, link);
}

static int __cdecl cp_linkdetected2(t_hts_callbackarg *carg, httrackp *opt,
                                    char *link, const char *tag) {
  return CHAIN_PREV(carg, linkdetected2)(CHAIN_PCARG, opt, link, tag);
}

static int __cdecl cp_xfrstatus(t_hts_callbackarg *carg, httrackp *opt,
                                lien_back *back) {
  return CHAIN_PREV(carg, xfrstatus)(CHAIN_PCARG, opt, back);
}

static int __cdecl cp_savename(t_hts_callbackarg *carg, httrackp *opt,
                               const char *adr, const char *fil,
                               const char *ref_adr, const char *ref_fil,
                               char *save) {
  return CHAIN_PREV(carg, savename)(CHAIN_PCARG, opt, adr, fil, ref_adr,
                                    ref_fil, save);
}

static int __cdecl cp_sendhead(t_hts_callbackarg *carg, httrackp *opt,
                               char *buff, const char *adr, const char *fil,
                               const char *ref_adr, const char *ref_fil,
                               htsblk *outgoing) {
  return CHAIN_PREV(carg, sendhead)(CHAIN_PCARG, opt, buff, adr, fil, ref_adr,
                                    ref_fil, outgoing);
}

static int __cdecl cp_receivehead(t_hts_callbackarg *carg, httrackp *opt,
                                  char *buff, const char *adr, const char *fil,
                                  const char *ref_adr, const char *ref_fil,
                                  htsblk *incoming) {
  return CHAIN_PREV(carg, receivehead)(CHAIN_PCARG, opt, buff, adr, fil,
                                       ref_adr, ref_fil, incoming);
}

/* A hook chained onto an unset slot gets the engine default as prev. */
static int st_chainprev(httrackp *unused, int argc, char **argv) {
  httrackp *const opt = hts_create_opt();
  char html[] = "<html></html>", link[] = "x.html", save[] = "x.html";
  char *page = html;
  int len = (int) strlen(html);

  /* Each named slot gets the hook that is chained below onto its field. */
  const struct {
    const char *name;
    uintptr_t fun;
  } hooks[] = {{"init", (uintptr_t) cp_init},
               {"free", (uintptr_t) cp_uninit},
               {"start", (uintptr_t) cp_start},
               {"end", (uintptr_t) cp_end},
               {"change-options", (uintptr_t) cp_chopt},
               {"preprocess-html", (uintptr_t) cp_preprocess},
               {"postprocess-html", (uintptr_t) cp_postprocess},
               {"check-html", (uintptr_t) cp_check_html},
               {"query", (uintptr_t) cp_query},
               {"query2", (uintptr_t) cp_query2},
               {"query3", (uintptr_t) cp_query3},
               {"loop", (uintptr_t) cp_loop},
               {"check-link", (uintptr_t) cp_check_link},
               {"check-mime", (uintptr_t) cp_check_mime},
               {"pause", (uintptr_t) cp_pause},
               {"save-file", (uintptr_t) cp_filesave},
               {"save-file2", (uintptr_t) cp_filesave2},
               {"link-detected", (uintptr_t) cp_linkdetected},
               {"link-detected2", (uintptr_t) cp_linkdetected2},
               {"transfer-status", (uintptr_t) cp_xfrstatus},
               {"save-name", (uintptr_t) cp_savename},
               {"send-header", (uintptr_t) cp_sendhead},
               {"receive-header", (uintptr_t) cp_receivehead}};
  size_t i;

  (void) unused;
  (void) argc;
  (void) argv;
  assertf(opt != NULL);
  assertf(!HAS_CALLBACK(opt, query2) && !HAS_CALLBACK(opt, query3));
  for (i = 0; i < sizeof(hooks) / sizeof(hooks[0]); i++)
    assertf(htswrap_read(opt, hooks[i].name) == 0);

  CHAIN_FUNCTION(opt, init, cp_init, NULL);
  CHAIN_FUNCTION(opt, uninit, cp_uninit, NULL);
  CHAIN_FUNCTION(opt, start, cp_start, NULL);
  CHAIN_FUNCTION(opt, end, cp_end, NULL);
  CHAIN_FUNCTION(opt, chopt, cp_chopt, NULL);
  CHAIN_FUNCTION(opt, preprocess, cp_preprocess, NULL);
  CHAIN_FUNCTION(opt, postprocess, cp_postprocess, NULL);
  CHAIN_FUNCTION(opt, check_html, cp_check_html, NULL);
  CHAIN_FUNCTION(opt, query, cp_query, NULL);
  CHAIN_FUNCTION(opt, query2, cp_query2, NULL);
  CHAIN_FUNCTION(opt, query3, cp_query3, NULL);
  CHAIN_FUNCTION(opt, loop, cp_loop, NULL);
  CHAIN_FUNCTION(opt, check_link, cp_check_link, NULL);
  CHAIN_FUNCTION(opt, check_mime, cp_check_mime, NULL);
  CHAIN_FUNCTION(opt, pause, cp_pause, NULL);
  CHAIN_FUNCTION(opt, filesave, cp_filesave, NULL);
  CHAIN_FUNCTION(opt, filesave2, cp_filesave2, NULL);
  CHAIN_FUNCTION(opt, linkdetected, cp_linkdetected, NULL);
  CHAIN_FUNCTION(opt, linkdetected2, cp_linkdetected2, NULL);
  CHAIN_FUNCTION(opt, xfrstatus, cp_xfrstatus, NULL);
  CHAIN_FUNCTION(opt, savename, cp_savename, NULL);
  CHAIN_FUNCTION(opt, sendhead, cp_sendhead, NULL);
  CHAIN_FUNCTION(opt, receivehead, cp_receivehead, NULL);
  assertf(HAS_CALLBACK(opt, query2) && HAS_CALLBACK(opt, query3));
  for (i = 0; i < sizeof(hooks) / sizeof(hooks[0]); i++)
    assertf(htswrap_read(opt, hooks[i].name) == hooks[i].fun);
  /* These slots have no string name. */
  assertf(htswrap_add(opt, "detect", (void *) cp_check_link) != 0);
  assertf(htswrap_add(opt, "parse", (void *) cp_check_link) != 0);
  assertf(htswrap_add(opt, "extsavename", (void *) cp_check_link) != 0);

  RUN_CALLBACK_NOARG(opt, init);
  assertf(RUN_CALLBACK0(opt, start) == 1);
  assertf(RUN_CALLBACK0(opt, chopt) == 1);
  assertf(RUN_CALLBACK4(opt, preprocess, &page, &len, "h", "/") == 1);
  assertf(RUN_CALLBACK4(opt, postprocess, &page, &len, "h", "/") == 1);
  assertf(page == html && len == (int) strlen(html));
  assertf(RUN_CALLBACK4(opt, check_html, html, len, "h", "/") == 1);
  assertf(strcmp(RUN_CALLBACK1(opt, query, "q"), "") == 0);
  assertf(strcmp(RUN_CALLBACK1(opt, query2, "q"), "") == 0);
  assertf(strcmp(RUN_CALLBACK1(opt, query3, "q"), "") == 0);
  assertf(RUN_CALLBACK3(opt, check_link, "h", "/", 200) == -1);
  assertf(RUN_CALLBACK4(opt, check_mime, "h", "/", "text/html", 200) == -1);
  RUN_CALLBACK1(opt, filesave, "f");
  RUN_CALLBACK6(opt, filesave2, "h", "/", "f", 1, 1, 0);
  assertf(RUN_CALLBACK1(opt, linkdetected, link) == 1);
  assertf(RUN_CALLBACK2(opt, linkdetected2, link, "<a") == 1);
  assertf(RUN_CALLBACK1(opt, xfrstatus, NULL) == 1);
  assertf(RUN_CALLBACK5(opt, savename, "h", "/", "r", "/", save) == 1);
  assertf(RUN_CALLBACK6(opt, sendhead, link, "h", "/", "r", "/", NULL) == 1);
  assertf(RUN_CALLBACK6(opt, receivehead, link, "h", "/", "r", "/", NULL) == 1);
  assertf(RUN_CALLBACK0(opt, end) == 1);
  RUN_CALLBACK_NOARG(opt, uninit);
  assertf(chain_hits == 21);

  /* Unsetting a slot restores the default, so a new chain still has a prev. */
  assertf(htswrap_add(opt, "check-link", NULL) == 0);
  assertf(htswrap_read(opt, "check-link") == 0);
  CHAIN_FUNCTION(opt, check_link, cp_check_link, NULL);
  assertf(RUN_CALLBACK3(opt, check_link, "h", "/", 200) == -1);
  assertf(chain_hits == 22);

  hts_free_opt(opt);
  return st_verdict("chainprev", 0);
}

/* Unescaping every id back to its own URL is what proves the map injective;
   make_content_id() in htslib.c says why that matters. */
static int st_contentid(httrackp *opt, int argc, char **argv) {
  /* "/p.gif" escapes to "-2egif", and the other two names spell that escape
     out, with the old marker and with the new one */
  static const char *const fils[] = {"/p.gif", "/pX2egif", "/p-2egif", NULL};
  char BIGSTK cid[HTS_URLMAXSIZE * 3];
  char BIGSTK url[HTS_URLMAXSIZE * 3];
  char BIGSTK back[HTS_URLMAXSIZE * 3];
  char fil[8];
  int failures = 0;
  int i, c;

  for (i = 0; fils[i] != NULL; i++) {
    make_content_id("www.example.com", fils[i], HTS_BUF(cid));
    snprintf(url, sizeof(url), "www.example.com%s", fils[i]);
    if (!cid_unescape(cid, HTS_BUF(back)) || strcmp(back, url) != 0) {
      printf("contentid: '%s' -> '%s' -> '%s'\n", url, cid, back);
      failures++;
    }
  }

  /* the login never reaches the id, and the scheme always does */
  {
    static const char *const logins[][2] = {
        {"alice:S3cretPw@127.0.0.1:8080", "127.0.0.1:8080"},
        {"https://alice:S3cretPw@h", "https://h"},
        {"alice@h", "h"},
        {"https:x@h", "h"},
        {"https://h", "https://h"},
    };
    size_t k;

    for (k = 0; k < sizeof(logins) / sizeof(logins[0]); k++) {
      make_content_id(logins[k][0], "/", HTS_BUF(cid));
      snprintf(url, sizeof(url), "%s/", logins[k][1]);
      if (!cid_unescape(cid, HTS_BUF(back)) || strcmp(back, url) != 0) {
        printf("contentid: '%s' -> '%s' -> '%s'\n", logins[k][0], cid, back);
        failures++;
      }
    }
  }

  /* every byte a path can carry, so no unescaped character is missed */
  for (c = 1; c <= 255; c++) {
    snprintf(fil, sizeof(fil), "/a%cb", c);
    snprintf(url, sizeof(url), "h%s", fil);
    make_content_id("h", fil, HTS_BUF(cid));
    if (!cid_unescape(cid, HTS_BUF(back)) || strcmp(back, url) != 0) {
      printf("contentid: byte %d -> '%s' -> '%s'\n", c, cid, back);
      failures++;
    }
  }

  /* a clip leaves room for the NUL */
  {
    char tiny[4];

    if (cid_unescape("abcd", HTS_BUF(tiny)) ||
        !cid_unescape("abc", HTS_BUF(tiny)) || strcmp(tiny, "abc") != 0) {
      printf("contentid: a 4-byte buffer took 4 bytes or refused 3\n");
      failures++;
    }
  }
  if (failures == 0)
    printf("contentid: OK\n");
  return failures != 0;
}

/* No capacity up to the whole id may abort, sizeof(void *) included. */
static int st_contentid_tail(httrackp *opt, int argc, char **argv) {
  static const char host[] = "www.example.com";
  static const char fil[] = "/abcdefghijklmnop";
  char full[256];
  char cid[256];
  const size_t full_len = make_content_id(host, fil, HTS_BUF(full));
  int failures = 0;
  size_t size;

  for (size = 1; size <= full_len + 1; size++) {
    size_t ret, len;

    if (size == sizeof(void *))
      continue; /* a caller passing that is the mistake the check is for */
    memset(cid, 'X', sizeof(cid));
    ret = make_content_id(host, fil, hts_buf_at(cid, size));
    len = strnlen(cid, size);
    if (len == size || ret > size || cid[size] != 'X' ||
        strncmp(cid, full, len) != 0) {
      printf("contentid-tail: size %d -> %d '%.*s'\n", (int) size, (int) ret,
             (int) len, cid);
      failures++;
    }
  }
  if (failures == 0)
    printf("contentid-tail: OK\n");
  return failures != 0;
}

/* Print the host each login parser finds in a URL address. */
static int st_userinfo(httrackp *opt, int argc, char **argv) {
  int i;

  for (i = 0; i < argc; i++)
    printf("host=%s end=%s login=%d\n", jump_identification_const(argv[i]),
           login_end(argv[i]), link_has_authorization(argv[i]));
  return 0;
}

/* Check how hts_escape_typed_login() rewrites a typed URL. */
static int st_typedlogin(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *url;
    const char *want;
  } rows[] = {
      {"http://u:p?w@h/", "http://u:p%3Fw@h/"},
      {"http://u:a?b#c\\d@h/", "http://u:a%3Fb%23c%5Cd@h/"},
      {"http://u:4471?Wv3m@h/", "http://u:4471%3FWv3m@h/"},
      {"http://u:?x@h/", "http://u:%3Fx@h/"},
      {"http://admin:Zq9x@ss?Wv3m@h/x?y#z",
       "http://admin:Zq9x@ss%3FWv3m@h/x?y#z"},
      {"u:p?w@h:80/x?q", "u:p%3Fw@h:80/x?q"},
      {"//u:p#w@h", "//u:p%23w@h"},
      {"ftp://u:p?w@h", "ftp://u:p%3Fw@h"},
      {"http://host:8099?e=a@b.com", "http://host:8099%3Fe=a@b.com"},
      {"http://u:p%3Fw@h/", "http://u:p%3Fw@h/"},
      {"http://u:p%3Fw@h/?a#b", "http://u:p%3Fw@h/?a#b"},
      {"http://h/x?a@b#c", "http://h/x?a@b#c"},
      {"http://h?a#b\\c", "http://h?a#b\\c"},
      {"http://u:p@h/x?a@b", "http://u:p@h/x?a@b"},
      {"http://u:p?w@[::1]:8080/x?y", "http://u:p%3Fw@[::1]:8080/x?y"},
      {"http://[::1]:80/x?a@b", "http://[::1]:80/x?a@b"},
  };

  char out[256];
  size_t i;
  int failures = 0;

  for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
    const hts_boolean ok = hts_escape_typed_login(rows[i].url, HTS_BUF(out));

    if (!ok || strcmp(out, rows[i].want) != 0) {
      printf("FAIL %s: %s\n", rows[i].url, out);
      failures++;
    } else if (!hts_escape_typed_login(rows[i].want, HTS_BUF(out)) ||
               strcmp(out, rows[i].want) != 0) {
      printf("FAIL twice %s: %s\n", rows[i].want, out);
      failures++;
    }
  }
  // an escape that does not fit is dropped whole
  if (hts_escape_typed_login("u:ab?@h", HTS_BUF_N(out, 6)) ||
      strcmp(out, "u:ab") != 0) {
    printf("FAIL short: %s\n", out);
    failures++;
  }
  printf("typedlogin: %d failure(s)\n", failures);
  return failures != 0;
}

/* Append " NAME=text" for a present span to OUT, a NUL as "\0". */
static void urlview_field(hts_buf out, const char *name, hts_span sp) {
  size_t len = strlen(out.p);
  size_t i;

  if (!hts_span_present(sp))
    return;
  snprintf(out.p + len, out.size - len, " %s=", name);
  for (i = 0; i < sp.len; i++) {
    len = strlen(out.p);
    snprintf(out.p + len, out.size - len, sp.p[i] != '\0' ? "%c" : "\\0",
             sp.p[i]);
  }
}

/* Describe *V as "ok=1 scheme=... host=...", leaving absent parts out. */
static const char *urlview_describe(hts_buf out, hts_boolean ok,
                                    const hts_url_view *v) {
  snprintf(out.p, out.size, "ok=%d", ok ? 1 : 0);
  urlview_field(out, "scheme", v->scheme);
  urlview_field(out, "userinfo", v->userinfo);
  urlview_field(out, "host", v->host);
  urlview_field(out, "port", v->port);
  urlview_field(out, "path", v->path);
  urlview_field(out, "query", v->query);
  urlview_field(out, "fragment", v->fragment);
  return out.p;
}

/* Does every span lie in [s, s + len), in order, the last one at the end, with
   a non-empty path starting at a terminator? */
static hts_boolean urlview_tiles(hts_span str, const hts_url_view *v) {
  const hts_span *const parts[] = {&v->scheme,  &v->userinfo, &v->host,
                                   &v->port,    &v->path,     &v->query,
                                   &v->fragment};
  const char *const end = str.p + str.len;
  const char *at = str.p;
  size_t i;

  /* memchr() over 4 bytes, because strchr() would match a NUL */
  if (!hts_span_present(v->host) || !hts_span_present(v->path) ||
      (!hts_span_empty(v->path) && memchr("/?#\\", v->path.p[0], 4) == NULL))
    return HTS_FALSE;
  for (i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
    const hts_span *const sp = parts[i];

    if (!hts_span_present(*sp))
      continue;
    if (sp->p < at || sp->len > (size_t) (end - sp->p))
      return HTS_FALSE;
    at = sp->p + sp->len;
  }
  return at == end ? HTS_TRUE : HTS_FALSE;
}

/* -#test=urlview [url...]: print each URL's view, or check the table. */
static int st_urlview(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *url;
    const char *want;
  } rows[] = {
      {"http://u:p@h:8080/x?q#f",
       "ok=1 scheme=http userinfo=u:p host=h port=8080 path=/x query=q "
       "fragment=f"},
      /* an '@' after the authority is not a login */
      {"http://h1?u=a@h2/x", "ok=1 scheme=http host=h1 path= query=u=a@h2/x"},
      {"http://h1#u=a@h2/x",
       "ok=1 scheme=http host=h1 path= fragment=u=a@h2/x"},
      {"http://h1\\u=a@h2/x", "ok=1 scheme=http host=h1 path=\\u=a@h2/x"},
      {"http://h/p@q/x", "ok=1 scheme=http host=h path=/p@q/x"},
      {"http://u@h/x?a@b",
       "ok=1 scheme=http userinfo=u host=h path=/x query=a@b"},
      {"http://h\\@evil/", "ok=1 scheme=http host=h path=\\@evil/"},
      /* the browser rule: the last '@' of the authority ends the login */
      {"http://u:p@q@h/", "ok=1 scheme=http userinfo=u:p@q host=h path=/"},
      {"http://@h/", "ok=1 scheme=http userinfo= host=h path=/"},
      /* '?' and '#' before any '/' */
      {"http://h?a/b", "ok=1 scheme=http host=h path= query=a/b"},
      {"http://h#a?b/c", "ok=1 scheme=http host=h path= fragment=a?b/c"},
      {"http://h?#", "ok=1 scheme=http host=h path= query= fragment="},
      {"http://h?", "ok=1 scheme=http host=h path= query="},
      /* IPv6 literals, ports and zone ids */
      {"http://[::1]:8080/x", "ok=1 scheme=http host=[::1] port=8080 path=/x"},
      {"http://[::1]/", "ok=1 scheme=http host=[::1] path=/"},
      {"http://[::1]:/", "ok=1 scheme=http host=[::1] port= path=/"},
      {"http://[fe80::1%25eth0]:80/",
       "ok=1 scheme=http host=[fe80::1%25eth0] port=80 path=/"},
      {"http://u:p@[::1]:1/", "ok=1 scheme=http userinfo=u:p host=[::1] port=1 "
                              "path=/"},
      {"http://[::1/x", "ok=0 scheme=http host=[::1 path=/x"},
      {"http://[::1]x:80/", "ok=0 scheme=http host=[::1]x:80 path=/"},
      /* empty host */
      {"http:///x", "ok=1 scheme=http host= path=/x"},
      {"http://:80/", "ok=1 scheme=http host= port=80 path=/"},
      {"file:///etc/x", "ok=1 scheme=file host= path=/etc/x"},
      {"", "ok=1 host= path="},
      /* scheme-less: an adr starts at its authority */
      {"h:80/x", "ok=1 host=h port=80 path=/x"},
      {"example.com", "ok=1 host=example.com path="},
      {"localhost:8080", "ok=1 host=localhost port=8080 path="},
      {"//u@h/x", "ok=1 userinfo=u host=h path=/x"},
      {"u:p@h", "ok=1 userinfo=u:p host=h path="},
      /* schemes */
      {"HTTPS://U@H/", "ok=1 scheme=HTTPS userinfo=U host=H path=/"},
      {"gopher://u@h/x", "ok=1 scheme=gopher userinfo=u host=h path=/x"},
      {"connect:proxy:443", "ok=1 scheme=connect host=proxy port=443 path="},
      {"http:h/x", "ok=1 scheme=http host=h path=/x"},
      {"HTTP:h/x", "ok=1 scheme=HTTP host=h path=/x"},
      {"File://u@h/x", "ok=1 scheme=File userinfo=u host=h path=/x"},
      {"a+b://u@h/x", "ok=1 scheme=a+b userinfo=u host=h path=/x"},
      {"a.b://h/", "ok=1 scheme=a.b host=h path=/"},
      {"a-b://h/", "ok=1 scheme=a-b host=h path=/"},
      {"1x://u@h/", "ok=1 host=1x port= path=//u@h/"},
      /* ports */
      {"http://h:65535/", "ok=1 scheme=http host=h port=65535 path=/"},
      {"http://h:0/", "ok=1 scheme=http host=h port=0 path=/"},
      {"http://h:/", "ok=1 scheme=http host=h port= path=/"},
      {"http://h:65536/", "ok=0 scheme=http host=h port=65536 path=/"},
      {"http://h:99999999999999999999/",
       "ok=0 scheme=http host=h port=99999999999999999999 path=/"},
      {"http://h:8a/", "ok=0 scheme=http host=h port=8a path=/"},
      {"http://h:-1/", "ok=0 scheme=http host=h port=-1 path=/"},
      {"http://h:1:2/", "ok=0 scheme=http host=h port=1:2 path=/"},
  };

  /* A string with LEN bytes, which may hold a NUL. */
  static const struct {
    const char *s;
    size_t len;
    const char *want;
  } bounded[] = {
      {"http://h/xyz?q", 9, "ok=1 scheme=http host=h path=/"},
      {"http:", 4, "ok=1 host=http path="},
      {"http://h\0x@evil:80/p", 20,
       "ok=1 scheme=http userinfo=h\\0x host=evil port=80 path=/p"},
  };

  static const struct {
    const char *s;
    size_t len;
  } tokens[] = {{"http:", 5}, {"http", 4}, {"gopher:", 7}, {"//", 2},
                {"/", 1},     {"u", 1},    {":", 1},       {"@", 1},
                {"?", 1},     {"#", 1},    {"\\", 1},      {"[", 1},
                {"]", 1},     {"80", 2},   {"h", 1},       {"\0", 1}};

  const size_t ntok = sizeof(tokens) / sizeof(tokens[0]);
  char out[512];
  hts_url_view v;
  size_t i, j, k;
  int failures = 0;

  (void) opt;
  if (argc > 0) {
    int a;

    for (a = 0; a < argc; a++) {
      const hts_boolean ok = hts_url_view_parse(hts_span_of(argv[a]), &v);

      printf("%s\n", urlview_describe(HTS_BUF(out), ok, &v));
    }
    return 0;
  }
  for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
    const hts_boolean ok = hts_url_view_parse(hts_span_of(rows[i].url), &v);

    urlview_describe(HTS_BUF(out), ok, &v);
    if (strcmp(out, rows[i].want) != 0) {
      printf("FAIL %s: %s\n", rows[i].url, out);
      failures++;
    }
  }
  /* LEN bounds the read, and a NUL is an ordinary byte */
  for (i = 0; i < sizeof(bounded) / sizeof(bounded[0]); i++) {
    const hts_boolean ok =
        hts_url_view_parse(hts_span_at(bounded[i].s, bounded[i].len), &v);

    if (strcmp(urlview_describe(HTS_BUF(out), ok, &v), bounded[i].want) != 0) {
      printf("FAIL bounded %s: %s\n", bounded[i].s, out);
      failures++;
    }
  }
  /* every string of up to three tokens, in a buffer with no NUL after it */
  for (i = 0; i < ntok * ntok * ntok + ntok * ntok + ntok + 1; i++) {
    char s[32];
    char *buf;
    size_t len = 0;

    for (j = i, k = 0; j != 0 && k < 3; j = (j - 1) / ntok, k++) {
      const size_t t = (j - 1) % ntok;

      memcpy(s + len, tokens[t].s, tokens[t].len);
      len += tokens[t].len;
    }
    buf = malloct(len != 0 ? len : 1);
    memcpy(buf, s, len);
    (void) hts_url_view_parse(hts_span_at(buf, len), &v);
    if (!urlview_tiles(hts_span_at(buf, len), &v)) {
      printf("FAIL tiles (%d bytes) %.*s\n", (int) len, (int) len, s);
      failures++;
    }
    freet(buf);
  }
  printf("urlview: %d failure(s)\n", failures);
  return failures != 0;
}

/* -#test=clienthints <user-agent>: the Sec-CH-UA* values it implies. */
static int st_clienthints(httrackp *opt, int argc, char **argv) {
  hts_client_hints ch;

  if (argc != 1) {
    fprintf(stderr, "clienthints: takes a user-agent\n");
    return 1;
  }
  if (!hts_client_hints_of(argv[0], &ch))
    printf("none\n");
  else
    printf("ua=%s mobile=?%d platform=%s\n", ch.ua, ch.mobile ? 1 : 0,
           ch.platform);
  return 0;
}

/* -#test=headerverdict <line> [earlier...] prints hts_custom_header_verdict()
   for a -%X line following the earlier ones. */
static int st_headerverdict(httrackp *opt, int argc, char **argv) {
  static const char *const names[] = {"sent",
                                      "dropped-orphan-fold",
                                      "dropped-malformed",
                                      "dropped-framing",
                                      "sent-replaces-earlier",
                                      "sent-unless-engine-overrides"};
  char headers[1024];
  hts_header_verdict v;
  int i;

  headers[0] = '\0';
  for (i = 1; i < argc; i++) {
    strcatbuff(headers, argv[i]);
    strcatbuff(headers, "\r\n");
  }
  v = hts_custom_header_verdict(argc > 1 ? headers : NULL, argv[0]);
  if ((size_t) v >= sizeof(names) / sizeof(names[0]))
    return 1;
  printf("%s=%d\n", names[v], (int) v);
  return 0;
}

/* -#test=browserfamily <user-agent> prints the browser whose tables it gets. */
static int st_browserfamily(httrackp *opt, int argc, char **argv) {
  if (argc != 1) {
    fprintf(stderr, "browserfamily: takes a user-agent\n");
    return 1;
  }
  printf("%s\n", st_family_name(hts_browser_family_of(argv[0])));
  return 0;
}

/* -#test=headerorder <none|chrome|firefox> <dest> prints a request's header
   order, and fails unless it names every header once. */
static int st_headerorder(httrackp *opt, int argc, char **argv) {
  const int n = http_header_slot_count();
  const unsigned char *order;
  unsigned char seen[64];
  hts_browser_family family;
  int dest, i;

  if (argc != 2 || n > (int) sizeof(seen)) {
    fprintf(stderr, "headerorder: takes <none|chrome|firefox> <dest>\n");
    return 1;
  }
  if (!st_family_of(argv[0], &family) || !st_dest_of(argv[1], &dest))
    return 1;
  order = http_header_order(family, dest);
  memset(seen, 0, sizeof(seen));
  for (i = 0; i < n; i++) {
    if (order[i] >= n || seen[order[i]]++ != 0) {
      printf("slot %d repeats or is out of range\n", order[i]);
      return 1;
    }
    printf("%s%s", i != 0 ? "," : "", http_header_slot_name(order[i]));
  }
  printf("\n");
  return 0;
}

/* A module that cannot be recorded leaves opt->libHandles as it was. */
static int st_libhandlesoom(httrackp *opt, int argc, char **argv) {
  const htslibhandles saved = opt->libHandles;
  hts_boolean added;
  int ok, all;

  opt->libHandles.count = 0;
  opt->libHandles.handles = NULL;
  hts_realloct_fault_selftest = 1;
  added = hts_libhandles_add(opt, NULL, "first");
  hts_realloct_fault_selftest = 0;
  ok = !added && opt->libHandles.count == 0 && opt->libHandles.handles == NULL;
  printf("empty list: ok=%d\n", ok);
  all = ok;

  ok = hts_libhandles_add(opt, NULL, "first") && opt->libHandles.count == 1;
  printf("control: ok=%d\n", ok);
  all = all && ok;

  hts_realloct_fault_selftest = 1;
  added = hts_libhandles_add(opt, NULL, "second");
  hts_realloct_fault_selftest = 0;
  ok = !added && opt->libHandles.count == 1 &&
       strcmp(opt->libHandles.handles[0].moduleName, "first") == 0;
  printf("one module: ok=%d\n", ok);
  all = all && ok;

  freet(opt->libHandles.handles[0].moduleName);
  freet(opt->libHandles.handles);
  opt->libHandles = saved;
  printf("libhandlesoom self-test %s\n", all ? "OK" : "FAILED");
  return all ? 0 : 1;
}

/* plug_wrapper refuses, and unplugs, a module it cannot record. */
static int st_plugoom(httrackp *opt, int argc, char **argv) {
  const int before = opt->libHandles.count;
  int ret, ok, all;

  if (argc < 1) {
    printf("usage: -#test=plugoom <module>\n");
    return 1;
  }
  hts_realloct_fault_selftest = 1;
  ret = plug_wrapper(opt, argv[0], argv[0], hts_buf_none());
  hts_realloct_fault_selftest = 0;
  ok = ret == 0 && opt->libHandles.count == before;
  printf("refused: ret=%d ok=%d\n", ret, ok);
  all = ok;

  ret = plug_wrapper(opt, argv[0], argv[0], hts_buf_none());
  ok = ret == 1 && opt->libHandles.count == before + 1;
  printf("control: ret=%d ok=%d\n", ret, ok);
  all = all && ok;
  printf("plugoom self-test %s\n", all ? "OK" : "FAILED");
  return all ? 0 : 1;
}

/* The libc functions the htsctype.h helpers stand in for. */
static const struct {
  const char *name;
  int (*libc)(int);
  int (*hts)(int);
  hts_boolean returns_char; /* rather than a yes/no */
} st_ctype_pairs[] = {
    {"isdigit", isdigit, hts_isdigit, HTS_FALSE},
    {"isupper", isupper, hts_isupper, HTS_FALSE},
    {"islower", islower, hts_islower, HTS_FALSE},
    {"isalpha", isalpha, hts_isalpha, HTS_FALSE},
    {"isalnum", isalnum, hts_isalnum, HTS_FALSE},
    {"isxdigit", isxdigit, hts_isxdigit, HTS_FALSE},
    {"isspace", isspace, hts_isspace, HTS_FALSE},
    {"tolower", tolower, hts_tolower, HTS_TRUE},
    {"toupper", toupper, hts_toupper, HTS_TRUE},
};

/* Does each helper give the "C" locale's answer for EOF and every byte? */
static hts_boolean st_ctype_matches_c(void) {
  hts_boolean ok = HTS_TRUE;
  size_t i;
  int c;

  setlocale(LC_ALL, "C");
  for (i = 0; i < sizeof(st_ctype_pairs) / sizeof(st_ctype_pairs[0]); i++) {
    for (c = EOF; c <= 255; c++) {
      const int want = st_ctype_pairs[i].libc(c),
                got = st_ctype_pairs[i].hts(c);

      if (st_ctype_pairs[i].returns_char ? want != got : !want != !got) {
        printf("ctype C: %s(%d) is %d, libc says %d\n", st_ctype_pairs[i].name,
               c, got, want);
        ok = HTS_FALSE;
      }
    }
    /* a negative char is undefined for libc: no class, case unchanged */
    for (c = -128; c < EOF; c++) {
      if (st_ctype_pairs[i].hts(c) !=
          (st_ctype_pairs[i].returns_char ? c : 0)) {
        printf("ctype C: %s(%d) is %d\n", st_ctype_pairs[i].name, c,
               st_ctype_pairs[i].hts(c));
        ok = HTS_FALSE;
      }
    }
  }
  return ok;
}

/* Does hts_strtod_c() round every value as the "C" locale's strtod() does? */
static hts_boolean st_strtod_matches_c(void) {
  static const char *const odd[] = {"1.005",
                                    "0.123456789",
                                    "1e22",
                                    "0.07",
                                    "123456789012345",
                                    "9007199254740993",
                                    "1e-5",
                                    "86400.001",
                                    "2.5E-3",
                                    "-0.07",
                                    "5e",
                                    "-x",
                                    "7e+2",
                                    "0.07000000000000000000000",
                                    "1000e22",
                                    "123000e20"};
  hts_boolean ok = HTS_TRUE;
  char buf[32];
  int n;

  setlocale(LC_ALL, "C");
  for (n = 0; n < 200000 + (int) (sizeof(odd) / sizeof(odd[0])); n++) {
    const char *s = buf;

    if (n < 100000)
      snprintf(buf, sizeof(buf), "%d.%03d", n / 1000, n % 1000);
    else if (n < 200000)
      snprintf(buf, sizeof(buf), "0.%05d", n - 100000);
    else
      s = odd[n - 200000];
    /* stored, so x87 compares doubles rather than 80-bit values */
    volatile double got = hts_strtod_c(s, NULL), want = strtod(s, NULL);

    if (got != want) {
      printf("strtod C: %s reads %.17g, libc says %.17g\n", s, got, want);
      ok = HTS_FALSE;
    }
  }
  return ok;
}

/* Sun, 06 Nov 1994 08:49:37, the RFC 9110 example date. */
static void st_locale_date(struct tm *tm) {
  memset(tm, 0, sizeof(*tm));
  tm->tm_year = 94;
  tm->tm_mon = 10;
  tm->tm_mday = 6;
  tm->tm_wday = 0;
  tm->tm_hour = 8;
  tm->tm_min = 49;
  tm->tm_sec = 37;
}

/* Prints which libc answers this locale changes, so the caller knows the
   locale really took effect. */
static void st_locale_libc_diverges(const char *name) {
  struct tm tm;
  char buf[256];
  int c, high = 0;

  printf("libc-diverges %s:", name);
#ifdef _WIN32
  if (_stricmp("I", "i") != 0 || toupper('i') != 'I')
#else
  if (strcasecmp("I", "i") != 0 || toupper('i') != 'I')
#endif
    printf(" case");
  for (c = 0x80; c <= 0xff; c++)
    high |= isalpha(c);
  if (high)
    printf(" isalpha");
  if (strtod("0.5", NULL) != 0.5)
    printf(" strtod");
  st_locale_date(&tm);
  if (strftime(buf, sizeof(buf), "%a %b", &tm) == 0 ||
      strcmp(buf, "Sun Nov") != 0)
    printf(" strftime");
  printf("\n");
}

/* Prints a failed check of the engine under locale name, and clears *ok. */
static void st_locale_check(hts_boolean *ok, const char *name, int cond,
                            const char *what) {
  if (!cond) {
    printf("locale %s: FAIL %s\n", name, what);
    *ok = HTS_FALSE;
  }
}

/* Do the engine's own parsers and formatters ignore this locale? */
static hts_boolean st_locale_engine_ok(const char *name) {
  hts_boolean ok = HTS_TRUE;
  struct tm tm;
  char buf[256];
  const char *end;
  double rate, pmin, pmax;
  int c;

  st_locale_date(&tm);
  time_rfc822(HTS_BUF(buf), &tm);
  st_locale_check(&ok, name, strcmp(buf, "Sun, 06 Nov 1994 08:49:37 GMT") == 0,
                  "time_rfc822");
  st_locale_check(&ok, name, optrate_read("0.5", &rate) == 3 && rate == 0.5,
                  "optrate_read");
  st_locale_check(&ok, name,
                  optpause_read("1.5:2.5", &pmin, &pmax) == 2 && pmin == 1.5 &&
                      pmax == 2.5,
                  "optpause_read");
  st_locale_check(&ok, name,
                  hts_strtod_c(" -2.5e1x", &end) == -25 && *end == 'x',
                  "hts_strtod_c");
  st_locale_check(&ok, name,
                  optpause_read(" 5:10 ", &pmin, &pmax) == 2 &&
                      optpause_read("5", &pmin, &pmax) == 1 &&
                      optpause_read("5:", &pmin, &pmax) == 0 &&
                      optpause_read("5x", &pmin, &pmax) == 0 &&
                      optpause_read("0x10", &pmin, &pmax) == 0,
                  "optpause_read junk");
  st_locale_check(&ok, name,
                  optrate_read("0x5", &rate) == 3 && rate == -1 &&
                      optrate_read("5x", &rate) == 1 && rate == 5 &&
                      optrate_read("10x", &rate) == 2 && rate == 10 &&
                      optrate_read("x", &rate) == 1 && rate == -1 &&
                      optrate_read("1.0x", &rate) == 3 && rate == 1,
                  "optrate_read hex");
  st_locale_check(&ok, name,
                  hts_strcasecmp("INDEX.HTML", "index.html") == 0 &&
                      hts_strncasecmp("Iz", "iy", 1) == 0 &&
                      hts_strcasecmp("\xc9", "\xe9") != 0,
                  "hts_strcasecmp");
  for (c = 0x80; c <= 0xff; c++)
    st_locale_check(&ok, name, !hts_isalpha(c) && hts_toupper(c) == c,
                    "high byte");
  st_locale_check(&ok, name, hts_toupper('i') == 'I' && hts_tolower('I') == 'i',
                  "dotless i");
  return ok;
}

/* Runs the engine's text handling under each named locale, as a host that
   calls setlocale() would. */
static int st_locale(httrackp *opt, int argc, char **argv) {
  hts_boolean ok = st_ctype_matches_c();
  int i;

  (void) opt;
  if (ok)
    printf("ctype C: ok\n");
  if (st_strtod_matches_c())
    printf("strtod C: ok\n");
  else
    ok = HTS_FALSE;
  ok = st_locale_engine_ok("C") && ok;
  for (i = 0; i < argc; i++) {
    if (setlocale(LC_ALL, argv[i]) == NULL) {
      printf("locale %s: unavailable\n", argv[i]);
      continue;
    }
    st_locale_libc_diverges(argv[i]);
    if (st_locale_engine_ok(argv[i]))
      printf("locale %s: ok\n", argv[i]);
    else
      ok = HTS_FALSE;
  }
  setlocale(LC_ALL, "C");
  return ok ? 0 : 1;
}

/* Does buf hold a cap-clipped string of full bytes, canary untouched? */
static hts_boolean st_sized_len_ok(const char *buf, size_t cap, size_t full) {
  return memchr(buf, '\0', cap) == buf + (full < cap ? full : cap - 1) &&
         st_sized_guard_ok(buf, cap);
}

/* The deprecated forms are what these measure, so silence them here only. */
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
static void st_qsec2str_legacy(char *st, TStamp t) { qsec2str(st, t); }

static void st_infostatuscode_legacy(char *msg, int code) {
  infostatuscode(msg, code);
}
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

/* The duration, date and status writers clip to the size they are given. */
static int st_lib_sized(httrackp *opt, int argc, char **argv) {
  /* Each row exercises one branch of the duration formatter. */
  static const struct {
    TStamp t;
    const char *want;
  } durs[] = {{3 * 86400 + 2 * 3600 + 4 * 60 + 5,
               "3 days, 2 hours 4 minutes 5 seconds"},
              {7445, "2 hours 4 minutes 5 seconds"},
              {245, "4 minutes 5 seconds"},
              {5, "5 seconds"}};

  static const char qdur[] = "2147483647d,23h,59min59s";

  /* clipped, one byte short, an exact fit, and the unknown-code fallback */
  static const struct {
    int code;
    size_t cap;
    const char *want;
  } codes[] = {{404, 4, "Not Found"},
               {404, 9, "Not Found"},
               {404, 10, "Not Found"},
               {799, 8, "Unknown error"},
               {799, 14, "Unknown error"}};
  static const char date[] = "Sun, 06 Nov 1994 08:49:37 GMT";
  static const char mdate[] = "Tue, 29 Feb 2000 00:00:00 GMT";
  /* The caps are 8 bytes, one byte short, and an exact fit. */
  const size_t rcaps[] = {8, sizeof(date) - 1, sizeof(date)};
  char path[HTS_URLMAXSIZE];
  char gmt[256], local[256];
  struct tm tm;
  size_t i, k;
  int fail = 0;

  (void) opt;
  if (argc < 1)
    return 1;
  snprintf(path, sizeof(path), "%s/lib-sized.bin", argv[0]);
  {
    FILE *const fp = FOPEN(path, "wb");

    if (fp == NULL || fclose(fp) != 0 ||
        set_filetime_rfc822(path, mdate) != 0) {
      printf("lib-sized: cannot prepare %s\n", path);
      return 1;
    }
  }
  for (i = 0; i < sizeof(durs) / sizeof(durs[0]); i++) {
    const size_t len = strlen(durs[i].want);
    const size_t dcaps[] = {8, len, len + 1};

    for (k = 0; k < 3; k++) {
      char *buf = st_sized_alloc(dcaps[k]);

      sec2str(hts_buf_at(buf, dcaps[k]), durs[i].t);
      if (!st_sized_clip_ok(buf, dcaps[k], durs[i].want)) {
        printf("lib-sized: sec2str(%d) into %u bytes\n", (int) durs[i].t,
               (unsigned) dcaps[k]);
        fail = 1;
      }
      freet(buf);
    }
  }
  /* the clock may tick between calls, so later rows compare only lengths */
  time_gmt_rfc822(HTS_BUF(gmt));
  time_local_rfc822(HTS_BUF(local));
  if (strlen(gmt) < 4 || strcmp(gmt + strlen(gmt) - 4, " GMT") != 0 ||
      strstr(local, "GMT") != NULL) {
    printf("lib-sized: GMT is '%s' and local is '%s'\n", gmt, local);
    fail = 1;
  }
  st_locale_date(&tm);
  for (k = 0; k < 3; k++) {
    const size_t rcap = rcaps[k];
    char *buf = st_sized_alloc(rcap);

    time_rfc822(hts_buf_at(buf, rcap), &tm);
    if (!st_sized_clip_ok(buf, rcap, date)) {
      printf("lib-sized: time_rfc822 into %u bytes\n", (unsigned) rcap);
      fail = 1;
    }
    if (!get_filetime_rfc822(path, hts_buf_at(buf, rcap)) ||
        !st_sized_clip_ok(buf, rcap, mdate)) {
      printf("lib-sized: get_filetime_rfc822 into %u bytes\n", (unsigned) rcap);
      fail = 1;
    }
    time_gmt_rfc822(hts_buf_at(buf, rcap));
    if (!st_sized_len_ok(buf, rcap, strlen(gmt))) {
      printf("lib-sized: time_gmt_rfc822 into %u bytes\n", (unsigned) rcap);
      fail = 1;
    }
    time_local_rfc822(hts_buf_at(buf, rcap));
    if (!st_sized_len_ok(buf, rcap, strlen(local))) {
      printf("lib-sized: time_local_rfc822 into %u bytes\n", (unsigned) rcap);
      fail = 1;
    }
    freet(buf);
  }
  for (k = 0; k < 4; k++) {
    /* one byte short, an exact fit, and the 32 bytes qsec2str() assumes */
    const size_t qcaps[] = {8, sizeof(qdur) - 1, sizeof(qdur), 32};
    char *buf = st_sized_alloc(qcaps[k]);
    const TStamp longest = (TStamp) 2147483647 * 86400 + 86399;

    if (k == 3)
      st_qsec2str_legacy(buf, longest);
    else
      qsec2str_sized(buf, qcaps[k], longest);
    if (!st_sized_clip_ok(buf, qcaps[k], qdur)) {
      printf("lib-sized: qsec2str into %u bytes wrote '%.32s'\n",
             (unsigned) qcaps[k], buf);
      fail = 1;
    }
    freet(buf);
  }
  for (i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
    char *buf = st_sized_alloc(codes[i].cap);

    infostatuscode_sized(buf, codes[i].cap, codes[i].code);
    if (!st_sized_clip_ok(buf, codes[i].cap, codes[i].want)) {
      printf("lib-sized: infostatuscode(%d) into %u bytes\n", codes[i].code,
             (unsigned) codes[i].cap);
      fail = 1;
    }
    freet(buf);
  }
  {
    /* the longest reason phrase fits the 64 bytes infostatuscode() assumes */
    const char *want = "";
    int code = 0, c;
    char *buf = st_sized_alloc(64);

    for (c = 100; c < 600; c++) {
      const char *const text = infostatuscode_const(c);

      if (text != NULL && strlen(text) > strlen(want)) {
        want = text;
        code = c;
      }
    }
    st_infostatuscode_legacy(buf, code);
    if (strlen(want) < 30 || !st_sized_clip_ok(buf, 64, want)) {
      printf("lib-sized: infostatuscode(%d) wrote '%.64s'\n", code, buf);
      fail = 1;
    }
    freet(buf);
  }
  for (k = 5; k <= 6; k++) {
    /* fslash converts on every platform; one byte short leaves "" */
    char *buf = st_sized_alloc(k);

    if (!st_sized_clip_ok(fslash(hts_buf_at(buf, k), "a\\b\\c"), k,
                          k == 6 ? "a/b/c" : "")) {
      printf("lib-sized: fslash into %u bytes wrote '%.6s'\n", (unsigned) k,
             buf);
      fail = 1;
    }
    freet(buf);
  }
  (void) UNLINK(path);
  return st_verdict("lib-sized", fail);
}

/* hts_stop_requested() sees each kind of stop, and hts_log_off() mutes both
   streams. */
static int st_embedder_calls(httrackp *opt, int argc, char **argv) {
  FILE *const saved_log = opt->log;
  FILE *const saved_errlog = opt->errlog;
  int err = 0;

  (void) argc;
  (void) argv;
  ST_FAIL_IF(err, hts_stop_requested(NULL));
  hts_store_release_int(&opt->state.stop, 0);
  hts_store_release_int(&opt->state.exit_xh, 0);
  ST_FAIL_IF(err, hts_stop_requested(opt));
  /* a callback returning 0 raises exit_xh alone */
  hts_store_release_int(&opt->state.exit_xh, 1);
  ST_FAIL_IF(err, !hts_stop_requested(opt));
  hts_store_release_int(&opt->state.exit_xh, 0);
  opt->log = NULL; /* hts_request_stop() logs its request */
  hts_request_stop(opt, HTS_FALSE);
  ST_FAIL_IF(err, !hts_stop_requested(opt));
  hts_store_release_int(&opt->state.stop, 0);
  ST_FAIL_IF(err, hts_stop_requested(opt));
  /* the resumable stop raises both flags */
  hts_request_stop(opt, HTS_TRUE);
  ST_FAIL_IF(err, !hts_stop_requested(opt) || !hts_is_exiting(opt));
  hts_store_release_int(&opt->state.stop, 0);
  ST_FAIL_IF(err, !hts_stop_requested(opt));
  hts_store_release_int(&opt->state.exit_xh, 0);
  ST_FAIL_IF(err, hts_stop_requested(opt));

  opt->log = stdout;
  opt->errlog = stderr;
  hts_log_off(opt);
  ST_FAIL_IF(err, opt->log != NULL || opt->errlog != NULL);
  hts_log_off(NULL);
  opt->log = saved_log;
  opt->errlog = saved_errlog;
  if (!err)
    printf("embedder-calls: OK\n");
  return err;
}

/* What the per-opt log hook and the global log callback last saw. */
static struct {
  int calls, level, seq, global_seq, next_seq, global_calls, other_calls;
  void *userdef;
  char msg[256];
} st_loghook;

static void st_loghook_global(httrackp *opt, int type, const char *format,
                              va_list args) {
  (void) opt;
  (void) type;
  (void) format;
  (void) args;
  st_loghook.global_seq = ++st_loghook.next_seq;
  st_loghook.global_calls++;
}

static void st_loghook_other(t_hts_callbackarg *carg, httrackp *opt, int level,
                             const char *msg) {
  (void) carg;
  (void) opt;
  (void) level;
  (void) msg;
  st_loghook.other_calls++;
}

/* A hook that stops the mirror on an error, and hts_request_stop() logs one. */
static void st_loghook_reenter(t_hts_callbackarg *carg, httrackp *opt,
                               int level, const char *msg) {
  (void) carg;
  (void) msg;
  st_loghook.calls++;
  if (level == LOG_ERROR) {
    (void) hts_request_stop(opt, HTS_FALSE);
    hts_log_print(opt, LOG_ERROR, "logged from the hook");
  }
}

static void st_loghook_fun(t_hts_callbackarg *carg, httrackp *opt, int level,
                           const char *msg) {
  (void) opt;
  st_loghook.calls++;
  st_loghook.level = level;
  st_loghook.seq = ++st_loghook.next_seq;
  st_loghook.userdef = CALLBACKARG_USERDEF(carg);
  strclipbuff(st_loghook.msg, sizeof(st_loghook.msg), msg);
  errno = EINVAL; /* the engine must restore its own */
}

/* The log hook gets each line its opt lets through, as the log file would. */
static int st_loghook_run(httrackp *unused, int argc, char **argv) {
  httrackp *const opt = hts_create_opt();
  httrackp *const other = hts_create_opt();
  static const char token[] = "s3cretToken42";
  char errbuf[HTS_STRERROR_SIZE];
  char want[256];
  int tag = 0;
  int err = 0;

  (void) unused;
  (void) argc;
  (void) argv;
  assertf(opt != NULL && other != NULL);
  memset(&st_loghook, 0, sizeof(st_loghook));
  CHAIN_FUNCTION(opt, log, st_loghook_fun, &tag);
  opt->log = NULL; /* Android's case: no log file */
  opt->debug = LOG_NOTICE;
  other->log = NULL;
  other->debug = LOG_TRACE;
  CHAIN_FUNCTION(other, log, st_loghook_other, NULL);

  hts_log_print(opt, LOG_WARNING, "plain %d", 42);
  ST_FAIL_IF(err, st_loghook.calls != 1 || st_loghook.level != LOG_WARNING);
  ST_FAIL_IF(err, strcmp(st_loghook.msg, "plain 42") != 0);
  ST_FAIL_IF(err, st_loghook.userdef != &tag);

  /* above opt->debug, as the log file would drop it */
  hts_log_print(opt, LOG_DEBUG, "too verbose");
  ST_FAIL_IF(err, st_loghook.calls != 1);

  /* another opt's message never reaches this hook */
  hts_log_print(other, LOG_ERROR, "elsewhere");
  ST_FAIL_IF(err, st_loghook.calls != 1 || st_loghook.other_calls != 1);

  /* the global callback runs first */
  hts_set_log_vprint_callback(st_loghook_global);
  hts_log_print(opt, LOG_ERROR, "both");
  hts_set_log_vprint_callback(NULL);
  ST_FAIL_IF(err, st_loghook.calls != 2 || st_loghook.global_seq == 0 ||
                      st_loghook.global_seq > st_loghook.seq);

  /* the errno reason the file gets, and errno survives the hook */
  errno = ENOENT;
  hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "open %s", "x");
  ST_FAIL_IF(err, errno != ENOENT);
  snprintf(want, sizeof(want), "open x: %s",
           hts_strerror(ENOENT, HTS_BUF(errbuf)));
  ST_FAIL_IF(err, st_loghook.level != LOG_ERROR);
  ST_FAIL_IF(err, strcmp(st_loghook.msg, want) != 0);

  hts_secret_add(opt, hts_span_of(token), HTS_SECRET_HEADER);
  hts_log_print(opt, LOG_ERROR, "sent %s here", token);
  ST_FAIL_IF(err, strcmp(st_loghook.msg, "sent *** here") != 0);
  /* Lines logged from the hook skip it, and still reach the global callback,
     rather than recursing until the stack runs out. */
  CHAIN_FUNCTION(other, log, st_loghook_reenter, NULL);
  st_loghook.calls = 0;
  st_loghook.global_calls = 0;
  hts_set_log_vprint_callback(st_loghook_global);
  hts_log_print(other, LOG_ERROR, "first");
  hts_set_log_vprint_callback(NULL);
  ST_FAIL_IF(err, st_loghook.calls != 1 || st_loghook.global_calls != 3);
  hts_log_print(other, LOG_ERROR, "again");
  ST_FAIL_IF(err, st_loghook.calls != 2);

  if (err)
    fprintf(stderr, "loghook: last message \"%s\" level %d\n", st_loghook.msg,
            st_loghook.level);

  hts_free_opt(other);
  hts_free_opt(opt);
  return st_verdict("loghook", err);
}

/* Print, for each "address port", whether a crawl may connect to it while a
   panel listens on argv[0]. */
static int st_panel(httrackp *opt, int argc, char **argv) {
  int i;

  (void) opt;
  if (argc < 3 || argc % 2 != 1) {
    fprintf(stderr, "usage: -#test=panel <panel-port> <address> <port>...\n");
    return 1;
  }
  hts_set_panel_port(atoi(argv[0]));
  for (i = 1; i + 1 < argc; i += 2) {
    SOCaddr a;

    memset(&a, 0, sizeof(a));
    if (inet_pton(AF_INET, argv[i], &a.m_addr.in.sin_addr) == 1) {
      a.m_addr.in.sin_family = AF_INET;
#if HTS_INET6 != 0
    } else if (inet_pton(AF_INET6, argv[i], &a.m_addr.in6.sin6_addr) == 1) {
      a.m_addr.in6.sin6_family = AF_INET6;
#endif
    } else {
      fprintf(stderr, "panel: bad address %s\n", argv[i]);
      hts_set_panel_port(0);
      return 1;
    }
    printf("%s %s %s\n", argv[i], argv[i + 1],
           hts_addr_is_panel(&a, atoi(argv[i + 1])) ? "refused" : "ok");
  }
  hts_set_panel_port(0);
  return 0;
}

/* Prints the path each typed file: URL opens, or "refused". */
static int st_local_file_path(httrackp *opt, int argc, char **argv) {
  int i;

  (void) opt;
  for (i = 0; i < argc; i++) {
    lien_adrfil af;
    char BIGSTK path[HTS_URLMAXSIZE * 2];
    const char *local;

    if (ident_url_absolute(hts_typed_url_start(argv[i]), &af) < 0 ||
        !hts_streq_ci(af.adr, "file://")) {
      printf("%s -> not-file\n", argv[i]);
      continue;
    }
    local = hts_local_file_path(unescape_http(HTS_SIZED(path), af.fil));
    printf("%s -> %s\n", argv[i], local != NULL ? local : "refused");
  }
  return 0;
}

const struct selftest_entry selftests_lib[] = {
    {"local-file-path", "<url>...",
     "a file: URL whose path names another host is refused",
     st_local_file_path},
    {"loghook", "", "the per-opt log hook sees what the opt logs",
     st_loghook_run},
    {"embedder-calls", "",
     "hts_stop_requested() sees every stop and hts_log_off() mutes the logs",
     st_embedder_calls},
    {"lib-sized", "<dir>",
     "the duration and date writers stay inside the buffer they are given",
     st_lib_sized},
    {"locale", "<locale>...", "text handling ignores the locale a host may set",
     st_locale},
    {"plugoom", "<module>", "a module that cannot be recorded is unplugged",
     st_plugoom},
    {"libhandlesoom", "", "a module that cannot be recorded changes nothing",
     st_libhandlesoom},
    {"userinfo", "<url>...", "the host each login parser finds in a URL",
     st_userinfo},
    {"typedlogin", "", "escape the ?, # and \\ of a typed URL's login",
     st_typedlogin},
    {"urlview", "[url...]", "the spans hts_url_view_parse() finds in a URL",
     st_urlview},
    {"clienthints", "<user-agent>",
     "the client hints a browser sending this User-Agent adds", st_clienthints},
    {"headerverdict", "<line> [earlier...]",
     "what the engine does with a -%X line", st_headerverdict},
    {"browserfamily", "<user-agent>",
     "the browser whose header tables this User-Agent gets", st_browserfamily},
    {"headerorder", "<none|chrome|firefox> <dest>",
     "the header order of a request from that browser", st_headerorder},
    {"panel", "<panel-port> <address> <port>...",
     "whether a crawl may connect to an address while a panel listens",
     st_panel},
    {"hashtable", "<count|file>", "coucal hashtable stress test", st_hashtable},
    {"strsafe", "[overflow|overflow-buff|overflow-src [str]]",
     "bounded string-op self-test", st_strsafe},
    {"duration", "<seconds>", "a duration as long and as short text",
     st_duration},
    {"mono", "", "the monotonic clock's units, never deadline and timeouts",
     st_mono},
    {"base64", "<hex:..|string> [repeat] [crlf] [size]",
     "base-64 of a repeated string, with a CRLF every 76 characters",
     st_base64},
    {"strsprintf", "",
     "StringSprintf and StringCatPrintf grow to fit at every capacity boundary",
     st_strsprintf},
    {"arena", "", "htsarena.h hands out addresses that never move", st_arena},
    {"pathcontained", "",
     "a \"..\" component, and a name carrying its own root, are refused; a "
     "\"..\" inside a name is not",
     st_pathcontained},
    {"arrays",
     "[overflow-capa|overflow-loop|push|single-eval|reserve-overflow|at-past-"
     "end]",
     "htsarrays.h growth reaches the requested room, or reports it failed",
     st_arrays},
    {"ucs4-oom", "", "a UCS4 re-encode the allocator refuses aborts",
     st_ucs4_oom},
    {"nul-replace", "", "a page's NUL bytes become DEL, a media list's a space",
     st_nul_replace},
    {"ucs2", "[oom]", "UCS2 to UTF-8 re-encoding, and its failure return",
     st_ucs2},
    {"lastchar", "",
     "last-char helpers never index before the buffer (#770, #781, #821)",
     st_lastchar},
    {"rtrim", "", "hts_rtrim never walks below the buffer", st_rtrim},
    {"uninit", "", "hts_uninit releases what hts_init sets up, twice safely",
     st_uninit},
    {"chartab", "", "HTS_BLANKS and lochar() over every byte", st_chartab},
    {"strcasecmp", "",
     "hts_strcasecmp compares the whole of both strings, ignoring case",
     st_strcasecmp},
    {"queryparam", "<url> <name> [size]", "the value %[param] reads for a key",
     st_queryparam},
    {"querysweep", "", "%[param] stays inside every buffer size it is given",
     st_querysweep},
    {"querynext", "[query]", "the fields the shared query iterator reads",
     st_querynext},
    {"normfil", "<path> [strip]", "the dedup key of a path, query sorted",
     st_normfil},
    {"unharm", "<path>", "a path after the link parser's partial decode",
     st_unharm},
    {"unharmsweep", "",
     "a partial decode never changes what a full decode of the path gives",
     st_unharmsweep},
    {"spandiff", "",
     "the span iterator matches the rule-list parsers it replaced",
     st_spandiff},
    {"buf", "[tail-overrun]",
     "the sizes HTS_BUF, HTS_BUF_N, hts_buf_skip and hts_buf_none give",
     st_buf},
    {"bufwrite", "[cpy|cat|catn|unterminated[-cpy|-catn]]",
     "the hts_buf write helpers copy, append, clip and print in bounds",
     st_bufwrite},
    {"buftry", "", "hts_buf_try_cpy and hts_buf_try_cat write all or refuse",
     st_buftry},
    {"span",
     "<next|nextsep|split|param|trim|copy|header|headersplit> [args] <text>",
     "the fields and copies the span primitive makes", st_span},
    {"spancmp", "", "span compares read a NUL as a byte and fold only A-Z",
     st_spancmp},
    {"spanindex", "", "the word a span matches in a NULL-terminated list",
     st_spanindex},
    {"spanlist", "", "the token a span list holds", st_spanlist},
    {"spanfind", "", "the byte a span finder stops at, from either end",
     st_spanfind},
    {"cinames", "", "hts_streq_ci and the prefix tests fold only A-Z",
     st_cinames},
    {"pathjoin", "", "hts_path_join() inserts one '/' and refuses a long path",
     st_pathjoin},
    {"headerparse", "<file>",
     "the fields treathead_opt() reads from each response in a file",
     st_headerparse},
    {"gmtime", "",
     "hts_gmtime() fills the caller's buffer, not a static (#794)", st_gmtime},
    {"secretheaders", "<text|hex:..>...",
     "the header tokens the log learns from each block, and how it shows it",
     st_secretheaders},
    {"secretslices", "<url> <headers> <text> [size]",
     "each slice of a text the log masks, after learning a login and tokens",
     st_secretslices},
    {"secrets", "",
     "the log hides a password it has seen in a login, and a header token "
     "anywhere",
     st_secrets},
    {"maskpw", "[list|addr <text>]",
     "the command-line echo masks the password of a URL login and nothing "
     "else",
     st_maskpw},
    {"y2038", "[dir]", "dates before and after 2038 read as 64-bit seconds",
     st_y2038},
    {"localtime", "<dir>",
     "hts_localtime() and get_filetime_rfc822()'s GMT labelling (#806)",
     st_localtime},
    {"random", "",
     "hts_random_bytes() fills exactly the requested length, and the hex "
     "writers",
     st_random},
    {"structcheck", "<dir>",
     "structcheck path guard and the <name>.txt rename it performs",
     st_structcheck},
#ifndef _WIN32
    {"sighandlers", "",
     "the signal handlers save errno and write with no locking output",
     st_sighandlers},
    {"sigterm", "", "the terminating ^C handler runs no atexit hook",
     st_sigterm},
#endif
    {"statrecv", "",
     "the received-bytes counter keeps every add from every thread",
     st_statrecv},
    {"contentid", "", "every .mht Content-ID unescapes back to its own URL",
     st_contentid},
    {"contentid-tail", "",
     "a Content-ID clips at every capacity, sizeof(void *) remainder included",
     st_contentid_tail},
    {"chainprev", "",
     "a plug-in that chains to an unset callback reaches the engine default",
     st_chainprev},
    {"final-status", "",
     "the end-of-mirror status line, its units and the items it leaves out",
     st_final_status},
    {"abicheck", "",
     "hts_abi_check() names the first struct whose size breaks its rule",
     st_abicheck},
    {NULL, NULL, NULL, NULL},
};
