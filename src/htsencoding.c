/* ------------------------------------------------------------ */
/*
HTTrack Website Copier, Offline Browser for Windows and Unix
Copyright (C) 2013 Xavier Roche and other contributors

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
/* File: Encoding conversion functions                          */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include <stdint.h>

#include "htsbase.h"
#include "htscharset.h"
#include "htsctype.h"
#include "htsencoding.h"
#include "htssafe.h"

/* static int decode_entity(const uint64_t hash, const size_t len);
 */
#include "htsentities.h"
#include "htsbuf.h"

/* 64-bit FNV-1a; must match htsentities.sh, which keys the entity table on it.
 */
#define HASH_INIT 0xcbf29ce484222325ULL
#define HASH_PRIME 0x100000001b3ULL

static HTS_INLINE HTS_UNUSED HTS_WRAPS uint64_t
hash_add(const uint64_t hash, const unsigned char c) {
  return (hash ^ c) * HASH_PRIME;
}

#define HASH_ADD(HASH, C) ((HASH) = hash_add((HASH), (unsigned char) (C)))

/* Write code point "uc" at "out" in "charset". Returns the bytes written, or 0
   when it cannot be written and the reference stays as source text. */
static size_t entity_write(const int uc, const hts_buf out, const char *charset,
                           const int flags) {
  size_t len = 0;

  if (uc <= 0)
    return 0;
  if (charset != NULL && hts_isCharsetUTF8(charset)) {
    len = hts_writeUTF8(uc, out);
  } else {
    size_t ulen;
    char buffer[32];
    if ((ulen = hts_writeUTF8(uc, HTS_BUF(buffer))) != 0) {
      const hts_boolean urlQuery = (flags & UNESCAPE_ENTITIES_URL_QUERY) != 0;
      char *s;
      buffer[ulen] = '\0';
      /* Strict for a query only: a substituted '?' must not pass for
         the code point the document wrote. */
      if (urlQuery) {
        s = hts_convertStringFromUTF8Strict(hts_span_of(buffer), charset);
      } else {
        s = hts_convertStringFromUTF8(hts_span_of(buffer), charset);
      }
      if (s != NULL) {
        const size_t sLen = strlen(s);
        if (sLen < out.size) {
          /* Do not copy \0. */
          memcpy(out.p, s, sLen);
          len = sLen;
        }
        freet(s);
      } else if (urlQuery) {
        /* URL Standard: an unrepresentable code point is written
           %26%23<decimal>%3B rather than left as source text. */
        char esc[32];
        const int escLen = snprintf(esc, sizeof(esc), "%%26%%23%d%%3B", uc);

        if (escLen > 0 && (size_t) escLen < out.size) {
          memcpy(out.p, esc, (size_t) escLen);
          len = (size_t) escLen;
        }
      }
    }
  }
  return len;
}

/* Is "c" a digit of a numeric reference, decimal or "hex"? */
static hts_boolean entity_digit(const char c, const int hex) {
  return hex ? hts_isxdigit((unsigned char) c) : hts_isdigit((unsigned char) c);
}

int hts_unescapeEntitiesWithCharset(const char *src, hts_buf dest,
                                    const char *charset) {
  return hts_unescapeEntitiesWithCharsetSpecial(src, dest, charset, 0);
}

int hts_unescapeEntitiesWithCharsetSpecial(const char *src, hts_buf dest,
                                           const char *charset,
                                           const int flags) {
  size_t i, j, ampStart, ampStartDest;
  int uc;
  int hex;
  size_t digits;
  uint64_t hash;

  assertf(dest.size != 0);
  for (i = 0, j = 0, ampStart = (size_t) -1, ampStartDest = 0, uc = -1, hex = 0,
      digits = 0, hash = HASH_INIT;
       src[i] != '\0'; i++) {
    /* HTML: a numeric reference ends at its last digit, ';' or not */
    if (ampStart != (size_t) -1 && uc != -1 && digits != 0 && src[i] != ';' &&
        !entity_digit(src[i], hex)) {
      hts_buf out = hts_buf_skip(dest, ampStartDest);
      size_t len;

      // in place, stop before src[i], which is not read yet
      if (src == dest.p)
        out.size = hts_min_size(out.size, i - ampStartDest);
      len = entity_write(uc, out, charset, flags);
      ampStart = (size_t) -1;
      if (len > 0)
        j = ampStartDest + len;
    }
    /* start of entity */
    if (src[i] == '&') {
      ampStart = i;
      ampStartDest = j;
      hash = HASH_INIT;
      uc = -1;
    }
    /* inside a potential entity */
    else if (ampStart != (size_t) -1) {
      /* &#..; entity */
      if (ampStart + 1 == i && src[ampStart + 1] == '#') {
        uc = 0;
        hex = 0;
        digits = 0;
      }
      /* &#x..; entity */
      else if (ampStart + 2 == i && src[ampStart + 1] == '#' &&
               (src[ampStart + 2] == 'x' || src[ampStart + 2] == 'X')) {
        hex = 1;
      }
      /* end of entity */
      else if (src[i] == ';') {
        size_t len;
        
        /* decode entity */
        if (uc == -1) {
          /* &foo; */
          uc = decode_entity(hash, /*&src[ampStart + 1],*/
                             i - ampStart - 1);
        }
        
        /* end */
        ampStart = (size_t) -1;

        len =
            entity_write(uc, hts_buf_skip(dest, ampStartDest), charset, flags);
        if (len > 0) {
          /* new dest position */
          j = ampStartDest + len;
          /* do not copy ; */
          continue;
        }
      }
      /* numerical entity */
      else if (uc != -1) {
        /* decimal */
        if (!hex) {
          if (src[i] >= '0' && src[i] <= '9') {
            const int h = src[i] - '0';
            /* Guard before multiplying: a codepoint past the Unicode max
               (0x10FFFF) is invalid anyway, so stop rather than overflow uc. */
            if (uc > (0x10FFFF - h) / 10) {
              ampStart = (size_t) -1;
            } else {
              uc = uc * 10 + h;
              digits++;
            }
          } else {
            /* abandon */
            ampStart = (size_t) -1;
          }
        }
        /* hex */
        else {
          const int h = hts_ehexh(src[i]);
          if (h != -1) {
            if (uc > (0x10FFFF - h) / 16) {
              ampStart = (size_t) -1;
            } else {
              uc = uc * 16 + h;
              digits++;
            }
          } else {
            /* abandon */
            ampStart = (size_t) -1;
          }
        }
      }
      /* alphanumerical entity */
      else {
        /* alphanum, capped at the longest name
         * '&CounterClockwiseContourIntegral;' (31) */
        if (i <= ampStart + 31 && ((src[i] >= '0' && src[i] <= '9') ||
                                   (src[i] >= 'A' && src[i] <= 'Z') ||
                                   (src[i] >= 'a' && src[i] <= 'z'))) {
          /* compute hash */
          HASH_ADD(hash, (unsigned char) src[i]);
        } else {
          /* abandon */
          ampStart = (size_t) -1;
        }
      }
    }

    /* reserve one byte for the trailing NUL written after the loop */
    if (j + 1 >= dest.size) {
      /* overflow */
      return -1;
    }
    if (src != dest.p || i != j) {
      dest.p[j] = src[i];
    }
    j++;
  }
  if (ampStart != (size_t) -1 && uc != -1 && digits != 0) {
    const size_t len =
        entity_write(uc, hts_buf_skip(dest, ampStartDest), charset, flags);
    if (len > 0)
      j = ampStartDest + len;
  }
  dest.p[j] = '\0';

  return 0;
}

int hts_unescapeEntities(const char *src, hts_buf dest) {
  return hts_unescapeEntitiesWithCharset(src, dest, "UTF-8");
}

int hts_unescapeUrlSpecial(const char *src, hts_buf dest, const int flags) {
  size_t i, j, lastI, lastJ, k, utfBufferJ, utfBufferSize;
  int seenQuery = 0;
  char utfBuffer[32];

  assertf(src != dest.p);
  assertf(dest.size != 0);

  for(i = 0, j = 0, k = 0, utfBufferJ = 0, utfBufferSize = 0,
      lastI = (size_t) -1, lastJ = (size_t) -1
      ; src[i] != '\0' ; i++) {
    char c = src[i];
    unsigned char cUtf = (unsigned char) c;

    /* Replacement for ' ' */
    if (c == '+' && seenQuery) {
      c = cUtf = ' ';
      k = 0;  /* cancel any sequence */
    }
    /* Escape sequence start */
    else if (c == '%' && hts_ehex(&src[i + 1]) != -1) {
      /* last known position of % written on destination
         copy blindly c, we'll rollback later */
      lastI = i;
      lastJ = j;
    }
    /* End of sequence seen */
    else if (lastI != (size_t) -1 && i == lastI + 2) {
      const char ec = (char) hts_ehex(&src[lastI + 1]); /* new character */
      cUtf = (unsigned char) ec;

      /* an escaped ASCII byte is not part of a sequence, as a raw one */
      if (cUtf < 0x80) {
        k = 0;
      }

      /* Shortcut for ASCII (do not unescape non-printable), unless the byte
         would complete a bare "%" or "%X" already written: "%2%65" */
      if ((cUtf < 0x80 && cUtf >= 32) && (flags & UNESCAPE_URL_NO_ASCII) == 0 &&
          !(hts_ehexh(ec) >= 0 && ((lastJ >= 1 && dest.p[lastJ - 1] == '%') ||
                                   (lastJ >= 2 && dest.p[lastJ - 2] == '%' &&
                                    hts_ehexh(dest.p[lastJ - 1]) >= 0)))) {
        /* Rollback new write position and character */
        j = lastJ;
        c = ec;
      }
    }
    /* ASCII (and not in %xx) */
    else if (cUtf < 0x80 && (lastI == (size_t) -1 || i != lastI + 1)) {
      k = 0;  /* cancel any sequence */
      if (c == '?' && !seenQuery) {
        seenQuery = 1;
      }
    }

    /* UTF-8 sequence in progress (either a raw or a %xx character) */
    if (cUtf >= 0x80) {
      /* Leading UTF ? */
      if (HTS_IS_LEADING_UTF8(cUtf)) {
        k = 0;  /* cancel any sequence */
      }

      /* Copy */
      if (k < sizeof(utfBuffer)) {
        /* First character */
        if (k == 0) {
          /* New destination-centric offset of utf-8 buffer beginning */
          if (lastI != (size_t) -1 && i == lastI + 2) {  /* just read a %xx */
            utfBufferJ = lastJ;  /* position of % */
          } else {
            utfBufferJ = j;      /* current position otherwise */
          }

          /* Sequence length */
          utfBufferSize = hts_getUTF8SequenceLength(cUtf);
        }

        /* Copy */
        utfBuffer[k++] = cUtf;

        /* Flush UTF-8 buffer when completed. */
        if (k == utfBufferSize) {
          const size_t nRead =
              hts_readUTF8(hts_span_at(utfBuffer, utfBufferSize), NULL);

          /* Reset UTF-8 buffer in all cases. */
          k = 0;

          /* Was the character read successfully ? */
          if (nRead == utfBufferSize) {
            /* the 'continue' below skips the NUL-reserve guard: re-check */
            if (utfBufferJ + utfBufferSize >= dest.size) {
              return -1;
            }

            /* Rollback write position to sequence start write position */
            j = utfBufferJ;

            /* Copy full character sequence */
            memcpy(&dest.p[j], utfBuffer, utfBufferSize);
            j += utfBufferSize;

            /* Skip current character */
            continue;
          }
        }
      }
    }

    /* reserve one byte for the trailing NUL written after the loop */
    if (j + 1 >= dest.size) {
      return -1;
    }

    /* Copy current */
    dest.p[j++] = c;
  }
  dest.p[j] = '\0';

  return 0;
}

int hts_unescapeUrl(const char *src, hts_buf dest) {
  return hts_unescapeUrlSpecial(src, dest, 0);
}
