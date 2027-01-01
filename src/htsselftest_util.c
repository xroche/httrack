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
/* File: htsselftest_util.c                                     */
/*       fixtures several self-test files share                 */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"
#include "htsshared.h" /* sockets, for st_socketpair() */

static const char *const st_families[] = {"none", "chrome", "firefox"};

hts_boolean st_dest_of(const char *name, int *dest) {
  for (*dest = HTS_FETCH_DEST_VIDEO; *dest >= 0; (*dest)--) {
    if (strcmp(hts_fetch_dest_name(*dest), name) == 0)
      return HTS_TRUE;
  }
  fprintf(stderr, "unknown destination: %s\n", name);
  return HTS_FALSE;
}

hts_boolean st_family_of(const char *name, hts_browser_family *family) {
  int i;

  for (i = 0; i < (int) (sizeof(st_families) / sizeof(st_families[0])); i++) {
    if (strcmp(st_families[i], name) == 0) {
      *family = (hts_browser_family) i;
      return HTS_TRUE;
    }
  }
  fprintf(stderr, "unknown browser family: %s\n", name);
  return HTS_FALSE;
}

const char *st_family_name(hts_browser_family family) {
  return st_families[family];
}

hts_boolean st_stamp_ns(const char *path, int64_t sec, int32_t nsec) {
#if defined(_WIN32)
  LPWSTR wpath = hts_pathToUCS2(path);
  ULARGE_INTEGER ticks;
  FILETIME ft;
  HANDLE h;
  hts_boolean ok;

  if (wpath == NULL)
    return HTS_FALSE;
  h = CreateFileW(wpath, FILE_WRITE_ATTRIBUTES,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  freet(wpath);
  if (h == INVALID_HANDLE_VALUE)
    return HTS_FALSE;
  ticks.QuadPart = (ULONGLONG) sec * 10000000ULL + (ULONGLONG) (nsec / 100);
  ft.dwLowDateTime = ticks.LowPart;
  ft.dwHighDateTime = ticks.HighPart;
  ok = SetFileTime(h, NULL, NULL, &ft) ? HTS_TRUE : HTS_FALSE;
  CloseHandle(h);
  return ok;
#elif defined(HAVE_UTIMENSAT)
  struct timespec times[2];

  times[0].tv_sec = times[1].tv_sec = (time_t) sec;
  times[0].tv_nsec = times[1].tv_nsec = (long) nsec;
  return utimensat(AT_FDCWD, path, times, 0) == 0 ? HTS_TRUE : HTS_FALSE;
#else
  STRUCT_UTIMBUF times;

  (void) nsec;
  times.actime = times.modtime = (time_t) sec;
  return UTIME(path, &times) == 0 ? HTS_TRUE : HTS_FALSE;
#endif
}

void st_put_file(const char *path, hts_span data) {
  FILE *const fp = FOPEN(path, "wb");

  assertf(fp != NULL);
  assertf(hts_fwrite_exact(data.p, data.len, fp));
  fclose(fp);
}

int st_sparse_file(const char *path, LLint size) {
  FILE *const fp = FOPEN(path, "wb");
  int err = 0;

  if (fp == NULL)
    return errno != 0 ? errno : EIO;
#ifdef _WIN32
  {
    /* NTFS allocates the hole unless asked not to; POSIX gives it for free.
       Best-effort: a non-sparse file still measures the same. */
    HANDLE h = (HANDLE) _get_osfhandle(_fileno(fp));
    DWORD ret;

    if (h != INVALID_HANDLE_VALUE)
      (void) DeviceIoControl(h, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, &ret, NULL);
  }
#endif
  if (fseeko(fp, size - 1, SEEK_SET) != 0 || fputc(0, fp) == EOF)
    err = errno != 0 ? errno : EIO;
  if (fclose(fp) != 0 && err == 0)
    err = errno != 0 ? errno : EIO;
  return err;
}

void st_read_file(const char *path, hts_buf buf) {
  char *all = readfile_utf8(path);

  buf.p[0] = '\0';
  if (all != NULL) {
    hts_buf_catn(buf, all, buf.size - 1);
    freet(all);
  }
}

char *st_slurp(const char *path, size_t *len) {
  LLint size;
  char *const buf = readfile2_utf8(path, &size);

  if (buf != NULL)
    *len = (size_t) size;
  return buf;
}

char *st_slurp_ansi(const char *path, size_t *len) {
  LLint size;
  char *const buf = readfile2(path, &size);

  if (buf != NULL)
    *len = (size_t) size;
  return buf;
}

/* Raw non-UTF-8 bytes cannot survive a Windows command line, so hostile inputs
   go as hex. */
size_t st_decode_body(const char *arg, hts_buf buf) {
  size_t n = 0;

  if (strncmp(arg, "hex:", 4) == 0) {
    const char *s = arg + 4;

    for (; s[0] != '\0' && s[1] != '\0' && n + 1 < buf.size; s += 2) {
      unsigned int byte;

      if (sscanf(s, "%2x", &byte) != 1)
        break;
      buf.p[n++] = (char) byte;
    }
    buf.p[n] = '\0';
  } else {
    (void) !hts_buf_put_span_clip(buf, hts_span_of(arg));
    n = strlen(buf.p);
  }
  return n;
}

/* The wiring hts_mirror() gives the naming path (htscore.c), and the teardown
   it owes: a self-test that leaks it cannot be run under LeakSanitizer. */
void st_mirror_wiring(httrackp *opt, struct_back **sback, hash_struct *hash,
                      hts_boolean backing) {
  *sback = backing ? back_new(opt, opt->maxsoc * 32 + 1024) : NULL;
  hash_init(opt, hash, opt->urlhack);
  hash->liens = (const lien_url *const *const *) &opt->liens;
  opt->hash = hash;
  assertf(hts_record_init(opt));
}

/* Everything a cache_back holds, freed. Called again mid-test where the cache
   is reopened read-only, since that drops the handles it already had. */
void st_cache_close(httrackp *opt, cache_back *cache) {
  if (cache->zipOutput != NULL) {
    zipClose(cache->zipOutput, NULL);
    cache->zipOutput = NULL;
  }
  if (cache->zipInput != NULL) {
    unzClose(cache->zipInput);
    cache->zipInput = NULL;
  }
  if (cache->lst != NULL) {
    fclose(cache->lst);
    cache->lst = opt->state.strc.lst = NULL;
  }
  if (cache->txt != NULL) {
    fclose(cache->txt);
    cache->txt = NULL;
  }
  if (cache->hashtable != NULL)
    coucal_delete(&cache->hashtable);
  if (cache->prev_saves != NULL)
    coucal_delete(&cache->prev_saves);
  if (cache->prev_refs != NULL)
    coucal_delete(&cache->prev_refs);
}

/* Torn down in XH_extuninit's order (htscore.c). */
void st_mirror_wiring_free(httrackp *opt, cache_back *cache,
                           struct_back **sback, hash_struct *hash) {
  hts_record_free(opt);
  back_free(sback);
  st_cache_close(opt, cache);
  hash_free(hash);
  opt->hash = NULL; /* it pointed at the caller's stack frame */
}

int st_verdict(const char *label, int err) {
  printf("%s: %s\n", label, err ? "FAIL" : "OK");
  return err;
}

#define ST_SIZED_POISON 'Z'

char *st_sized_alloc(size_t cap) {
  char *const buf = malloct(cap + ST_SIZED_GUARD);

  assertf(buf != NULL && cap != 0);
  memset(buf, ST_SIZED_POISON, cap + ST_SIZED_GUARD);
  buf[0] = '\0';
  return buf;
}

hts_boolean st_sized_guard_ok(const char *buf, size_t cap) {
  size_t i;

  for (i = cap; i < cap + ST_SIZED_GUARD; i++) {
    if (buf[i] != ST_SIZED_POISON)
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

hts_boolean st_sized_clip_ok(const char *buf, size_t cap, const char *want) {
  const size_t full = strlen(want);
  const size_t n = full < cap ? full : cap - 1;

  return memchr(buf, '\0', cap) == buf + n && strncmp(buf, want, n) == 0 &&
         st_sized_guard_ok(buf, cap);
}

// mkdir path, tolerating one that already exists; a failure keeps its errno.
hts_boolean st_mkdir_at(const char *path, size_t n, const char *who) {
  if (MKDIR(path) != 0 && errno != EEXIST) {
    const int err = errno;

    fprintf(stderr, "%s: mkdir failed at %u chars: %s\n", who, (unsigned) n,
            strerror(err));
    errno = err;
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

// UTF-16 units a UTF-8 run costs, which is what Windows measures MAX_PATH in.
// A stray byte is charged short, and short only ever builds a longer path.
size_t st_utf16_units(hts_span s) {
  size_t units = 0;

  for (size_t i = 0; i < s.len; i++) {
    const unsigned char c = (unsigned char) s.p[i];

    if ((c & 0xC0) == 0x80) {
      continue; /* continuation byte: charged with its lead */
    }
    units += c >= 0xF0 ? 2 : 1; /* outside the BMP is a surrogate pair */
  }
  return units;
}

void st_print_escaped(hts_span s) {
  for (size_t i = 0; i < s.len; i++) {
    const unsigned char c = (unsigned char) s.p[i];

    if (c == '\\')
      printf("\\\\");
    else if (c < 0x20 || c >= 0x7f)
      printf("\\x%02x", c);
    else
      putchar(c);
  }
}

// Build a tree under dir whose deepest path clears MAX_PATH (260): an optional
// non-ASCII first segment, then ASCII ones (#133). 0 on failure; *baselen is
// where teardown must stop, and is written on every path.
size_t st_mkdeep(hts_buf buf, const char *dir, const char *nseg,
                 const char *who, size_t *baselen) {
  // 40-char segments: each under the 255 per-component limit \\?\ can't lift.
  static const char seg[] = "/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  const size_t room = buf.size - (sizeof(seg) + ST_LEAF_ROOM);
  size_t n = (size_t) snprintf(buf.p, buf.size, "%s", dir);

  assertf(buf.size > sizeof(seg) + ST_LEAF_ROOM);
  if (baselen != NULL) {
    *baselen = 0;
  }
  if (n >= room) {
    goto too_long;
  }
  while (n > 0 && (buf.p[n - 1] == '/' || buf.p[n - 1] == '\\')) {
    buf.p[--n] = '\0';
  }
  if (baselen != NULL) {
    *baselen = n;
  }
  if (nseg != NULL) {
    const size_t nseglen = strlen(nseg);

    if (nseglen >= room - n) { /* room - n > 0 above */
      goto too_long;
    }
    memcpybuff(buf.p + n, nseg, nseglen + 1);
    n += nseglen;
    if (!st_mkdir_at(buf.p, n, who)) {
      return 0;
    }
  }
  // Loop on the limit itself, over the whole path: an arithmetic bound landed
  // exactly on 260 for some base lengths, a byte count on a non-ASCII base.
  while (st_utf16_units(hts_span_at(buf.p, n)) <= 260) {
    if (n >= room) {
      goto too_long;
    }
    memcpybuff(buf.p + n, seg, sizeof(seg));
    n += sizeof(seg) - 1;
    if (!st_mkdir_at(buf.p, n, who)) {
      return 0;
    }
  }
  /* what every caller depends on */
  assertf(st_utf16_units(hts_span_at(buf.p, n)) > 260);
  return n;

too_long:
  fprintf(stderr, "%s: base dir too long (%u chars)\n", who, (unsigned) n);
  return 0;
}

void parsediff_fail(parsediff_stats *st, const char *site, const char *in,
                    const char *arg, const char *old, const char *cur) {
  st->failures++;
  if (st->failures <= 20) {
    printf("%s differs on '%.80s' (%zu bytes) arg '%.40s': old "
           "'%.80s' new '%.80s'\n",
           site, in, strlen(in), arg, old, cur);
    fflush(stdout); /* a later abort must not swallow it */
  }
}

char *parsediff_run(char c, size_t n) {
  char *s = malloct(n + 1);

  assertf(s != NULL);
  memset(s, c, n);
  s[n] = '\0';
  return s;
}

void parsediff_random(String *out, uint32_t *seed, const char *const *alphabet,
                      size_t nalpha, int maxtok) {
  const int ntok =
      (int) ((*seed = *seed * 1103515245u + 12345u) >> 16) % maxtok;
  int t;

  for (t = 0; t < ntok; t++) {
    *seed = *seed * 1103515245u + 12345u;
    StringCat(*out, alphabet[(*seed >> 16) % nalpha]);
  }
}

/* See htsselftest_util.h. */
const char *st_live_result_name(hts_live_result r) {
  switch (r) {
  case HTS_LIVE_OK:
    return "OK";
  case HTS_LIVE_UNKNOWN:
    return "UNKNOWN";
  case HTS_LIVE_NOT_LIVE:
    return "NOT_LIVE";
  case HTS_LIVE_BAD_VALUE:
    return "BAD_VALUE";
  case HTS_LIVE_CLAMPED:
    return "CLAMPED";
  }
  return "?";
}

/* See htsselftest_util.h. */
hts_boolean st_socketpair_sized(T_SOC sv[2], int bufsize) {
  struct sockaddr_in sa;
  socklen_t len = sizeof(sa);
  T_SOC srv, cli, acc;

  memset(&sa, 0, sizeof(sa));
  sa.sin_family = AF_INET;
  sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if ((srv = (T_SOC) socket(AF_INET, SOCK_STREAM, 0)) == INVALID_SOCKET)
    return HTS_FALSE;
  if (bind(srv, (struct sockaddr *) &sa, sizeof(sa)) != 0 ||
      listen(srv, 1) != 0 ||
      getsockname(srv, (struct sockaddr *) &sa, &len) != 0) {
    deletesoc(srv);
    return HTS_FALSE;
  }
  if ((cli = (T_SOC) socket(AF_INET, SOCK_STREAM, 0)) == INVALID_SOCKET) {
    deletesoc(srv);
    return HTS_FALSE;
  }
  if ((bufsize != 0 &&
       setsockopt(cli, SOL_SOCKET, SO_RCVBUF, (const void *) &bufsize,
                  sizeof(bufsize)) != 0) ||
      connect(cli, (struct sockaddr *) &sa, sizeof(sa)) != 0 ||
      (acc = (T_SOC) accept(srv, NULL, NULL)) == INVALID_SOCKET) {
    deletesoc(cli);
    deletesoc(srv);
    return HTS_FALSE;
  }
  deletesoc(srv);
  if (bufsize != 0 &&
      setsockopt(acc, SOL_SOCKET, SO_SNDBUF, (const void *) &bufsize,
                 sizeof(bufsize)) != 0) {
    deletesoc(acc);
    deletesoc(cli);
    return HTS_FALSE;
  }
  sv[0] = acc;
  sv[1] = cli;
  return HTS_TRUE;
}

hts_boolean st_socketpair(T_SOC sv[2]) { return st_socketpair_sized(sv, 0); }
