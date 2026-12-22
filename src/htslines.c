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
/* File: htslines.c                                             */
/*       line readers for config files and an owner-only file   */
/*       opener, shared by the engine and htsserver             */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htslines.h"
#include "htslib.h"

#include <errno.h>
#include <string.h>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifndef _WIN32
/* May a secret go into fd as it is? A regular file never, because a reader
   that opened it earlier keeps reading. Otherwise a device, unless it is the
   terminal of someone other than owner or root, or a pipe of owner or root
   that nobody else may open. */
static hts_boolean private_as_is(int fd, const struct stat *st, uid_t owner) {
  if (S_ISCHR(st->st_mode) || S_ISBLK(st->st_mode))
    return !isatty(fd) || st->st_uid == owner || st->st_uid == 0; /* /dev/tty */
  return S_ISFIFO(st->st_mode) && (st->st_uid == owner || st->st_uid == 0) &&
         (st->st_mode & 077) == 0;
}

/* Open existing name for writing if private_as_is() allows it. On -1,
 *replace says whether a new file may take its place. */
static int open_existing(const char *name, uid_t owner, hts_boolean *replace) {
  struct stat st;
  /* without O_NONBLOCK, a pipe with no reader blocks forever */
  const int fd = open(name, O_WRONLY | O_NONBLOCK | O_NOCTTY);
  int fl, err;

  if (fd == -1) {
    *replace = errno == EACCES;
    return -1;
  }
  *replace = HTS_FALSE;
  if (fstat(fd, &st) != 0) {
    err = errno;
  } else if (!private_as_is(fd, &st, owner)) {
    *replace = HTS_TRUE;
    err = EPERM;
  } else if ((fl = fcntl(fd, F_GETFL)) == -1 ||
             fcntl(fd, F_SETFL, fl & ~O_NONBLOCK) == -1) {
    err = errno;
  } else {
    return fd;
  }
  close(fd);
  errno = err;
  return -1;
}

FILE *hts_fopen_private_as(const char *name, const char *mode, hts_boolean excl,
                           uid_t owner) {
  char catbuff[CATBUFF_SIZE];
  const char *const path = fconv(catbuff, sizeof(catbuff), name);
  const int flags = O_WRONLY | O_CREAT | O_EXCL;
  int fd;
  FILE *fp;

  /* O_EXCL makes a file only we can open, so only an existing one is checked */
  fd = open(path, flags, HTS_PROTECT_FILE);
  if (fd == -1 && errno == EEXIST && !excl) {
    hts_boolean replace;

    struct stat st;

    fd = open_existing(path, owner, &replace);
    /* only a file is replaced, never a link, a pipe or a device */
    if (fd == -1 && replace && lstat(path, &st) == 0 && S_ISREG(st.st_mode))
      fd = unlink(path) == 0 ? open(path, flags, HTS_PROTECT_FILE) : -1;
  }
  if (fd == -1)
    return NULL;
  fp = fdopen(fd, mode);
  if (fp == NULL) {
    const int err = errno;

    close(fd);
    errno = err;
  }
  return fp;
}
#endif

/* excl: fail if name exists. */
static FILE *fopen_private(const char *name, const char *mode,
                           hts_boolean excl) {
  /* "a" would silently become a rewrite */
  if (strcmp(mode, "w") != 0 && strcmp(mode, "wb") != 0) {
    errno = EINVAL;
    return NULL;
  }
#ifdef _WIN32
  {
    char catbuff[CATBUFF_SIZE];

    (void) excl;
    return FOPEN(fconv(catbuff, sizeof(catbuff), name), mode);
  }
#else
  return hts_fopen_private_as(name, mode, excl, geteuid());
#endif
}

FILE *hts_fopen_private(const char *name, const char *mode) {
  return fopen_private(name, mode, HTS_FALSE);
}

FILE *hts_fopen_private_new(const char *name, const char *mode) {
  return fopen_private(name, mode, HTS_TRUE);
}

hts_boolean hts_create_private(const char *name) {
  FILE *const fp = hts_fopen_private(name, "wb");

  if (fp == NULL)
    return HTS_FALSE;
  return fclose(fp) == 0;
}

/* Is c one of the bytes flags drop? */
static hts_boolean line_drops(int c, int flags) {
  return c == '\r' || ((flags & HTS_LINE_DROP_TAB) != 0 && c == '\t') ||
         ((flags & HTS_LINE_DROP_FF) != 0 && c == '\f') ||
         ((flags & HTS_LINE_DROP_NUL) != 0 && c == '\0');
}

/* How a line ends once trimmed, which decides whether it continues. */
typedef struct line_end {
  size_t run;        /* trailing backslashes */
  hts_boolean other; /* holds a byte besides those backslashes */
} line_end;

/* hts_readline(), also giving the number of bytes stored and how the whole
   line ends once trimmed, from every byte read, stored or not. */
static hts_boolean readline_end(FILE *fp, hts_buf s, int flags, size_t *len,
                                line_end *end) {
  hts_boolean cut = HTS_FALSE;
  hts_boolean lead = HTS_TRUE; /* only spaces and TABs so far */
  hts_boolean gap = HTS_FALSE; /* whitespace kept if a byte follows */
  size_t j = 0;
  int c;

  end->run = 0;
  end->other = HTS_FALSE;
  while ((c = fgetc(fp)) != EOF && c != '\n') {
    if (line_drops(c, flags))
      continue;
    if (is_realspace(c)) {
      if (!lead || (c != ' ' && c != '\t')) {
        lead = HTS_FALSE;
        gap = HTS_TRUE;
      }
    } else {
      if (gap) {
        end->other = HTS_TRUE;
        end->run = 0;
      }
      lead = gap = HTS_FALSE;
      if (c == '\\') {
        end->run++;
      } else {
        end->other = HTS_TRUE;
        end->run = 0;
      }
    }
    if (j + 1 < s.size)
      s.p[j++] = (char) c;
    else if (!is_realspace(c))
      cut = HTS_TRUE;
  }
  s.p[j] = '\0';
  *len = j;
  return cut;
}

hts_boolean hts_readline(FILE *fp, hts_buf s, int flags) {
  size_t len;
  line_end end;

  return readline_end(fp, s, flags, &len, &end);
}

int linput(FILE *fp, hts_buf s) {
  size_t len;
  line_end end;

  if (s.size < 1)
    return 0;
  (void) readline_end(fp, s, HTS_LINE_DROP_TAB | HTS_LINE_DROP_FF, &len, &end);
  return (int) len;
}

/* readline_end(), then the trim hts_readline_cpp() does on each line. */
static hts_boolean readline_trim(FILE *fp, hts_buf b, int flags, size_t *len,
                                 line_end *end) {
  char *const s = b.p;
  const hts_boolean cut = readline_end(fp, b, flags, len, end);
  size_t n = *len;
  size_t i = 0;

  while (n > 0 && is_realspace(s[n - 1]))
    s[--n] = '\0';
  while (i < n && (s[i] == ' ' || s[i] == '\t'))
    i++;
  if (i > 0) {
    memmove(s, s + i, n - i);
    n -= i;
    s[n] = '\0';
  }
  *len = n;
  return cut;
}

hts_boolean hts_readline_cpp(FILE *fp, hts_buf b, int flags) {
  char *const s = b.p;
  hts_boolean cut = HTS_FALSE;
  size_t rlen = 0;
  /* trailing backslashes of the whole joined line, stored or not */
  size_t run = 0;

  s[0] = '\0';
  do {
    size_t n;
    line_end end;

    if (run > 0) {
      run--;
      if (rlen > 0)
        s[--rlen] = '\0';
    }
    if (readline_trim(fp, hts_buf_skip(b, rlen), flags, &n, &end))
      cut = HTS_TRUE;
    rlen += n;
    run = end.other ? end.run : run + end.run;
  } while (run > 0);
  return cut;
}

hts_boolean hts_readline_alloc(FILE *fp, String *line, size_t limit,
                               int flags) {
  hts_boolean cut = HTS_FALSE;
  int c;

  StringClear(*line);
  while ((c = fgetc(fp)) != EOF && c != '\n') {
    if (line_drops(c, flags))
      continue;
    if (StringLength(*line) < limit)
      StringAddchar(*line, (char) c);
    else
      cut = HTS_TRUE;
  }
  return cut;
}
