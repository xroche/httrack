/* ------------------------------------------------------------ */
/*
HTTrack Website Copier, Offline Browser for Windows and Unix
Copyright (C) 2026 Xavier Roche and other contributors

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

Important notes:

- We hereby ask people using this source NOT to use it in purpose of grabbing
emails addresses, or collecting any other private information on persons.
This would disgrace our work, and spoil the many hard hours we spent on it.

Please visit our Website: http://www.httrack.com
*/

/* ------------------------------------------------------------ */
/* File: htsbuf.h                                               */
/*       writable buffer passed with its size                   */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTSBUF_DEFH
#define HTSBUF_DEFH

#include "htssafe.h"
#include "htsstrings.h"
#include "htsurlport.h"

#include <stdarg.h>
#include <stddef.h>
#include <string.h>

/* P holds SIZE writable bytes. It never converts implicitly to hts_span, and
   unlike htssafe.h's htsbuff it has no cursor. */
typedef struct {
  char *p;
  size_t size;
} hts_buf;

/* Returns SIZE bytes at P, for forwarding a pointer that came with its size. */
static inline HTS_UNUSED hts_buf hts_buf_at(char *p, size_t size) {
  hts_buf b;

  b.p = p;
  b.size = size;
  return b;
}

/* Returns the absent buffer, for an optional output the caller skips. */
static inline HTS_UNUSED hts_buf hts_buf_none(void) {
  return hts_buf_at(NULL, 0);
}

/* Append the bytes of S to BLK, as StringMemcat. S must not point into BLK. */
static inline HTS_UNUSED void StringCatSpan(String *blk, hts_span s) {
  StringRoom(*blk, s.len);
  if (s.len != 0) {
    memcpy(StringBuffRW(*blk) + StringLength(*blk), s.p, s.len);
    StringLength(*blk) += s.len;
  }
  StringBuffRW(*blk)[StringLength(*blk)] = '\0';
}

/* Replace the content of BLK with the bytes of S, as StringMemcpy. */
static inline HTS_UNUSED void StringCopySpan(String *blk, hts_span s) {
  StringLength(*blk) = 0;
  StringCatSpan(blk, s);
}

/* Is B the absent buffer, rather than one the caller passed? */
static inline HTS_UNUSED hts_boolean hts_buf_is_none(hts_buf b) {
  return b.p == NULL ? HTS_TRUE : HTS_FALSE;
}

/* Return B without its first OFF bytes, aborting unless a byte is left. */
static inline HTS_UNUSED hts_buf hts_buf_skip(hts_buf b, size_t off) {
  assertf(off < b.size);
  return hts_buf_at(b.p + off, b.size - off);
}

static inline HTS_UNUSED void hts_buf_cpy_(hts_buf b, const char *s,
                                           size_t s_size, const char *file,
                                           int line) {
  (void) strcpy_safe_(b.p, b.size, s, s_size,
                      "overflow while copying into a buffer", file, line);
}

static inline HTS_UNUSED void hts_buf_catn_(hts_buf b, const char *s,
                                            size_t s_size, size_t n,
                                            const char *file, int line) {
  (void) strncat_safe_(b.p, b.size, s, s_size, n,
                       "overflow while appending to a buffer", file, line);
}

/* Copy S into B, aborting at the caller's line unless it fits. */
#define hts_buf_cpy(B, S)                                                      \
  hts_buf_cpy_((B), (S), HTS_SIZEOF_SRC_(S), __FILE__, __LINE__)
/* Append S to B's text, aborting at the caller's line unless it fits. */
#define hts_buf_cat(B, S)                                                      \
  hts_buf_catn_((B), (S), HTS_SIZEOF_SRC_(S), (size_t) -1, __FILE__, __LINE__)
/* Append at most N bytes of S, aborting at the caller's line unless they fit.
 */
#define hts_buf_catn(B, S, N)                                                  \
  hts_buf_catn_((B), (S), HTS_SIZEOF_SRC_(S), (N), __FILE__, __LINE__)

/* Copy S into B, clipped to fit, as strclipbuff. TRUE if it all fit. */
static inline HTS_UNUSED hts_boolean hts_buf_cpy_clip(hts_buf b,
                                                      const char *s) {
  return strclipbuff(b.p, b.size, s);
}

/* Copy S into B as a C string. If it does not fit, return FALSE and leave B
   empty (a size-0 B is untouched). */
static inline HTS_UNUSED HTS_CHECK_RESULT hts_boolean
hts_buf_put_span(hts_buf b, hts_span s) {
  if (s.len >= b.size) {
    if (b.size != 0)
      b.p[0] = '\0';
    return HTS_FALSE;
  }
  memcpy(b.p, s.p, s.len);
  b.p[s.len] = '\0';
  return HTS_TRUE;
}

/* Copy S into B. FALSE, with B emptied, unless it all fits. */
static inline HTS_UNUSED HTS_CHECK_RESULT hts_boolean
hts_buf_try_cpy(hts_buf b, const char *s) {
  return hts_buf_put_span(b, hts_span_of(s));
}

/* Append S to B's text. FALSE, with B as it was, unless it all fits. */
static inline HTS_UNUSED HTS_CHECK_RESULT hts_boolean
hts_buf_try_cat(hts_buf b, const char *s) {
  char *const end = b.size != 0 ? (char *) memchr(b.p, '\0', b.size) : NULL;
  const size_t len = strlen(s);

  /* no NUL within B means its text already overflows it */
  if (end == NULL || len >= b.size - (size_t) (end - b.p))
    return HTS_FALSE;
  memcpy(end, s, len + 1);
  return HTS_TRUE;
}

/* Copy S as hts_buf_put_span does, but clip it to fit rather than empty B.
   TRUE if it all fit. */
static inline HTS_UNUSED HTS_CHECK_RESULT hts_boolean
hts_buf_put_span_clip(hts_buf b, hts_span s) {
  size_t n;

  if (b.size == 0)
    return HTS_FALSE;
  n = s.len < b.size ? s.len : b.size - 1;
  memcpy(b.p, s.p, n);
  b.p[n] = '\0';
  return n == s.len;
}

/* Append S at *LEN, where B's text ends, keeping B NUL-terminated. FALSE,
   with B and *LEN unchanged, unless it all fits. */
static inline HTS_UNUSED HTS_CHECK_RESULT hts_boolean
hts_buf_append(hts_buf b, size_t *len, hts_span s) {
  assertf(*len < b.size);
  if (s.len >= b.size - *len)
    return HTS_FALSE;
  memcpy(b.p + *len, s.p, s.len);
  *len += s.len;
  b.p[*len] = '\0';
  return HTS_TRUE;
}

/* hts_buf_append, but clip S to fit rather than refuse it. */
static inline HTS_UNUSED void hts_buf_append_clip(hts_buf b, size_t *len,
                                                  hts_span s) {
  assertf(*len < b.size);
  if (s.len >= b.size - *len)
    s.len = b.size - 1 - *len;
  /* fits once clipped */
  (void) !hts_buf_append(b, len, s);
}

/* Print into B, clipped to fit, as slprintfbuff. TRUE if it all fit. */
static inline HTS_UNUSED HTS_CHECK_RESULT HTS_PRINTF_FUN(2, 3) hts_boolean
    hts_buf_printf(hts_buf b, HTS_FORMAT_STRING const char *fmt, ...) {
  va_list args;
  hts_boolean fit;

  va_start(args, fmt);
  fit = vslprintfbuff(b.p, b.size, fmt, args);
  va_end(args);
  return fit;
}

/* hts_buf_printf for text meant to be clipped, as slprintfbuff_clip. */
static inline HTS_UNUSED HTS_PRINTF_FUN(2, 3) void hts_buf_printf_clip(
    hts_buf b, HTS_FORMAT_STRING const char *fmt, ...) {
  va_list args;

  va_start(args, fmt);
  (void) vslprintfbuff(b.p, b.size, fmt, args);
  va_end(args);
}

/* HTS_BUF(ARR) is the buffer over array ARR, and a pointer does not compile.
   HTS_BUF_N(ARR, N) is its first N bytes, and N past ARR does not compile. */
#ifdef htsbuff_must_be_array_
#define HTS_BUF_GUARD_(ARR) htsbuff_must_be_array_(ARR)
#else
#define HTS_BUF_GUARD_(ARR) 0
#endif
#define HTS_BUF(ARR) hts_buf_at((ARR), sizeof(ARR) + HTS_BUF_GUARD_(ARR))
#define HTS_BUF_N(ARR, N)                                                      \
  (HTS_COMPILE_ASSERT((N) <= sizeof(ARR)),                                     \
   hts_buf_at((ARR), (N) + HTS_BUF_GUARD_(ARR)))
/* Pass ARR and sizeof(ARR) to a (char *, size_t) callee. A pointer does not
   compile. */
#define HTS_SIZED(ARR) (ARR), sizeof(ARR) + HTS_BUF_GUARD_(ARR)

#endif
