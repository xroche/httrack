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
/* File: Strings                                                */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

/**
 * @file htsstrings.h
 * A growable String owns its buffer. Release it with StringFree(), or hand the
 * buffer over with StringAcquire(). Macros take the String itself as an
 * lvalue and evaluate each argument once.
 */

#ifndef HTS_STRINGS_DEFSTATIC
#define HTS_STRINGS_DEFSTATIC

/* System definitions. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Take the attribute helpers from their single definition: a partial copy here
   would win their #ifndef guard and starve later headers of the rest. */
#include "htsglobal.h"

/** Forward definitions **/
#ifndef HTS_DEF_FWSTRUCT_String
#define HTS_DEF_FWSTRUCT_String
typedef struct String String;
#endif
#ifndef HTS_DEF_STRUCT_String
#define HTS_DEF_STRUCT_String

/**
 * Growable string, whose buffer is allocated on the first write. A String
 * initialized with STRING_EMPTY or StringInit(), and one just freed or
 * acquired, has no buffer at all, so StringBuff() returns NULL rather than "".
 * An operation that writes content leaves it NUL-terminated at
 * buffer_[length_], but StringRoomTotal() and StringSetLength() write no
 * terminator, so neither leaves a readable C string behind.
 */
struct String {
  char *buffer_;    /**< owned content, NULL until the first write */
  size_t length_;   /**< bytes before the terminating NUL */
  size_t capacity_; /**< allocated size in bytes */
};
#endif

/** Allocator hooks. Define BOTH before including this header to replace them,
    because defining STRING_REALLOC alone also drops the default STRING_FREE.
    STRING_REALLOC returns NULL when it cannot allocate SIZE bytes. **/
#ifndef STRING_REALLOC
#define STRING_REALLOC(BUFF, SIZE) ((char *) realloc(BUFF, SIZE))

#define STRING_FREE(BUFF) free(BUFF)
#endif

/** Initializer for a String with no buffer. It frees nothing, so a String that
    already owns a buffer needs StringFree() first. **/
#define STRING_EMPTY {(char *) NULL, 0, 0}

/** Read-only content pointer, NULL until the String has been written to. The
    next growing operation invalidates it. **/
#define StringBuff(BLK) ((const char *) ((BLK).buffer_))

/** Read/write content pointer, with the same NULL and invalidation rules as
    StringBuff. **/
#define StringBuffRW(BLK) ((BLK).buffer_)

/** Content length in bytes, not counting the terminating NUL. **/
#define StringLength(BLK) ((BLK).length_)

/** Does the String hold at least one byte? **/
#define StringNotEmpty(BLK) (StringLength(BLK) > 0)

/** Allocated size in bytes. It covers the terminating NUL, except after
    StringSetBuffer or StringAttach, which do not count it. **/
#define StringCapacity(BLK) ((BLK).capacity_)

/** Byte at POS (read). No bounds check, so POS must be below StringLength. **/
#define StringSub(BLK, POS) (StringBuff(BLK)[POS])

/** Byte at POS (read/write). No bounds check, so POS must be below
    StringLength. **/
#define StringSubRW(BLK, POS) (StringBuffRW(BLK)[POS])

/** Byte POS positions from the end (read). POS==1 is the last byte, and POS
    must not exceed StringLength. **/
#define StringRight(BLK, POS) (*StringRight_(&(BLK), POS))

HTS_STATIC const char *StringRight_(const String *blk, size_t pos) {
  return &blk->buffer_[blk->length_ - pos];
}

/** Byte POS positions from the end (read/write). POS==1 is the last byte, and
    POS must not exceed StringLength. **/
#define StringRightRW(BLK, POS) (*StringRightRW_(&(BLK), POS))

HTS_STATIC char *StringRightRW_(String *blk, size_t pos) {
  return &blk->buffer_[blk->length_ - pos];
}

/** Drop the last byte and re-terminate. It does nothing to a String that holds
    no byte. **/
#define StringPopRight(BLK) StringPopRight_(&(BLK))

HTS_STATIC void StringPopRight_(String *blk) {
  if (blk->length_ > 0) {
    blk->buffer_[--blk->length_] = '\0';
  }
}

/** Report a failed allocation of @p size bytes and kill the process. The String
    operations return no status, so a caller cannot be told about the
    failure. **/
HTS_STATIC void StringOom_(size_t size) {
  fprintf(stderr, "String: out of memory allocating %lu bytes\n",
          (unsigned long) size);
  fflush(stderr); /* abort() flushes nothing; Windows buffers a piped stderr */
  abort();
}

/** Handle a failed allocation of SIZE bytes. Define it before including this
    header to override it. It must not return, because the caller would then
    write into a NULL buffer. **/
#ifndef STRING_OOM
#define STRING_OOM(SIZE) StringOom_(SIZE)
#endif

/** Grow the allocation so it holds at least CAPACITY bytes, the terminating NUL
    included. It never shrinks, it may move the buffer, it writes no terminator,
    and it aborts when the allocation fails. **/
#define StringRoomTotal(BLK, CAPACITY)                                         \
  StringRoomTotal_(&(BLK), (size_t) (CAPACITY))

HTS_STATIC void StringRoomTotal_(String *blk, const size_t capacity) {
  while (blk->buffer_ == NULL || blk->capacity_ < capacity) {
    const size_t maxcap = (size_t) -1;
    const size_t mincap = 16;
    const size_t cur = blk->capacity_;
    /* Past the halfway point cur*2 wraps below cur, which no further doubling
       climbs back out of; ask for the requested total instead. */
    const size_t newcap = cur < mincap       ? mincap
                          : cur > maxcap / 2 ? capacity
                                             : cur * 2;
    char *const buff = STRING_REALLOC(blk->buffer_, newcap);

    if (buff == NULL) {
      STRING_OOM(newcap);
    }
    blk->buffer_ = buff;
    blk->capacity_ = newcap;
  }
}

/** Reserve room for SIZE more content bytes after the current length, plus the
    terminating NUL. It may move the buffer. **/
#define StringRoom(BLK, SIZE) StringRoom_(&(BLK), (size_t) (SIZE))

HTS_STATIC void StringRoom_(String *blk, const size_t size) {
  StringRoomTotal_(blk, blk->length_ + size + 1);
}

/** Reserve room for SIZE more bytes and return the buffer start, so write at
    offset StringLength and then set the new length with StringSetLength. **/
#define StringBuffN(BLK, SIZE) StringBuffN_(&(BLK), SIZE)

HTS_STATIC char *StringBuffN_(String *blk, int size) {
  StringRoom(*blk, size);
  return StringBuffRW(*blk);
}

/** Largest buffer StringSprintf tries on a libc that does not report the length
    it needs. Once it reaches that size it gives up and empties the String. **/
#define STRING_SPRINTF_MAX ((size_t) 16 * 1024 * 1024)

/** Write the formatted output at offset START of BLK, growing to fit, and set
    the length to START plus its size. ARGS is left unconsumed. When the output
    cannot be produced (a conversion error, or a length past STRING_SPRINTF_MAX)
    BLK is cut back to its first START bytes. Use StringSprintf or
    StringCatPrintf. **/
HTS_STATIC
HTS_PRINTF_FUN(3, 0) void StringVprintfAt_(String *blk, const size_t start,
                                           HTS_FORMAT_STRING const char *fmt,
                                           va_list args) {
  size_t room =
      StringCapacity(*blk) > start + 256 ? StringCapacity(*blk) - start : 256;

  for (;;) {
    va_list copy;
    int ret;

    StringRoomTotal(*blk, start + room);
    va_copy(copy, args);
    ret = vsnprintf(StringBuffRW(*blk) + start, room, fmt, copy);
    va_end(copy);
    if (ret >= 0 && (size_t) ret < room) {
      StringBuffRW(*blk)[start + ret] = '\0';
      StringLength(*blk) = start + (size_t) ret;
      return;
    }
    if (ret >= 0) {
      room = (size_t) ret + 1; /* C99 said what it needs */
    } else if (room < STRING_SPRINTF_MAX) {
      room *= 2; /* pre-C99 msvcrt only says "too small" */
    } else {
      /* a conversion error returns -1 too, and no room ever fixes that */
      StringBuffRW(*blk)[start] = '\0';
      StringLength(*blk) = start;
      return;
    }
  }
}

/** Replace BLK's contents with the formatted output, growing to fit, so no
    fixed reserve has to bound an argument carrying remote input. No argument
    may point into BLK's own buffer, which this reallocates. The result is
    NUL-terminated, and is empty when the output cannot be produced (a
    conversion error, or a length past STRING_SPRINTF_MAX). **/
#define StringSprintf(BLK, ...) StringSprintf_(&(BLK), __VA_ARGS__)

HTS_STATIC HTS_PRINTF_FUN(2, 3) void StringSprintf_(
    String *blk, HTS_FORMAT_STRING const char *fmt, ...) {
  va_list args;

  va_start(args, fmt);
  StringVprintfAt_(blk, 0, fmt, args);
  va_end(args);
}

/** Append the formatted output to BLK, as StringSprintf does but keeping the
    current contents, which also stay when the output cannot be produced. **/
#define StringCatPrintf(BLK, ...) StringCatPrintf_(&(BLK), __VA_ARGS__)

HTS_STATIC HTS_PRINTF_FUN(2, 3) void StringCatPrintf_(
    String *blk, HTS_FORMAT_STRING const char *fmt, ...) {
  va_list args;

  va_start(args, fmt);
  StringVprintfAt_(blk, StringLength(*blk), fmt, args);
  va_end(args);
}

/** Set BLK to the empty state, with no buffer and no allocation. It frees
    nothing, so calling it on a String that owns a buffer leaks that buffer. **/
#define StringInit(BLK) StringInit_(&(BLK))

HTS_STATIC void StringInit_(String *blk) {
  blk->buffer_ = NULL;
  blk->capacity_ = 0;
  blk->length_ = 0;
}

/** Truncate the content to nothing, keeping the allocation. It allocates a
    buffer if the String has none, so StringBuff then returns "" and not
    NULL. **/
#define StringClear(BLK) StringClear_(&(BLK))

HTS_STATIC void StringClear_(String *blk) {
  blk->length_ = 0;
  StringRoom_(blk, 0);
  blk->buffer_[0] = '\0';
}

/** Set the content length to SIZE bytes, or to the strlen of the buffer when
    SIZE is negative, which needs a buffer to exist. It neither reallocates nor
    writes a terminator, so SIZE must fit the bytes already there. **/
#define StringSetLength(BLK, SIZE) StringSetLength_(&(BLK), SIZE)

HTS_STATIC void StringSetLength_(String *blk, const int size) {
  if (size >= 0) { /* signed: negative means strlen(buffer_) */
    blk->length_ = size;
  } else {
    blk->length_ = strlen(blk->buffer_);
  }
}

/** Free the owned buffer and reset BLK to the empty state. Safe to call on a
    String that owns nothing, and safe to call twice. **/
#define StringFree(BLK) StringFree_(&(BLK))

HTS_STATIC void StringFree_(String *blk) {
  if (blk->buffer_ != NULL) {
    STRING_FREE(blk->buffer_);
    blk->buffer_ = NULL;
  }
  blk->capacity_ = 0;
  blk->length_ = 0;
}

/** Take ownership of the NUL-terminated heap string STR, freeing BLK's current
    buffer first. STR must not be NULL, must come from the STRING_REALLOC
    allocator, and must not be used by the caller afterwards. The recorded
    capacity leaves out the NUL, so the next append reallocates. **/
#define StringSetBuffer(BLK, STR) StringSetBuffer_(&(BLK), STR)

HTS_STATIC void StringSetBuffer_(String *blk, char *str) {
  const size_t len = strlen(str);

  StringFree_(blk);
  blk->buffer_ = str;
  blk->capacity_ = len;
  blk->length_ = len;
}

/** Append SIZE bytes from STR, NUL bytes included as data, and re-terminate.
    STR must not point into BLK's own buffer, which may move. **/
#define StringMemcat(BLK, STR, SIZE) StringMemcat_(&(BLK), STR, (size_t) (SIZE))

HTS_STATIC void StringMemcat_(String *blk, const char *str, const size_t size) {
  StringRoom_(blk, size);
  if (size > 0) {
    memcpy(blk->buffer_ + blk->length_, str, size);
    blk->length_ += size;
  }
  blk->buffer_[blk->length_] = '\0';
}

/** Replace the content with SIZE bytes from STR, NUL bytes included as data.
    STR must not point into BLK's own buffer. **/
#define StringMemcpy(BLK, STR, SIZE) StringMemcpy_(&(BLK), STR, (size_t) (SIZE))

HTS_STATIC void StringMemcpy_(String *blk, const char *str, const size_t size) {
  blk->length_ = 0;
  StringMemcat_(blk, str, size);
}

/** Append the byte c and re-terminate. **/
#define StringAddchar(BLK, c)                                                  \
  do {                                                                         \
    String *const s__ = &(BLK);                                                \
    char c__ = (c);                                                            \
    StringRoom(*s__, 1);                                                       \
    StringBuffRW(*s__)[StringLength(*s__)++] = c__;                            \
    StringBuffRW(*s__)[StringLength(*s__)] = 0;                                \
  } while (0)

/** Hand the buffer over to the caller and reset *blk to the empty state. The
    caller owns the returned pointer and must release it with STRING_FREE().
    @return NULL when the String holds no buffer. **/
HTS_STATIC HTS_OWNED char *StringAcquire(String *blk) {
  char *buff = StringBuffRW(*blk);

  StringBuffRW(*blk) = NULL;
  StringCapacity(*blk) = 0;
  StringLength(*blk) = 0;
  return buff;
}

/** Return a copy of *src with its own allocation, which the caller releases
    with StringFree. The copy always owns a buffer, even when @p src owns
    none. **/
HTS_STATIC String StringDup(const String *src) {
  String s = STRING_EMPTY;

  StringMemcat(s, StringBuff(*src), StringLength(*src));
  return s;
}

/** Take ownership of *str, a NUL-terminated heap string, and set *str to NULL
    so the caller keeps no alias to it. It frees blk's current buffer first, so
    a NULL @p str or *str leaves @p blk empty. *str must come from the
    STRING_REALLOC allocator. **/
HTS_STATIC void StringAttach(String *blk, char **str) {
  StringFree(*blk);
  if (str != NULL && *str != NULL) {
    StringBuffRW(*blk) = *str;
    StringCapacity(*blk) = StringLength(*blk) = strlen(StringBuff(*blk));
    *str = NULL;
  }
}

/** Append the C string STR, up to its NUL. It does nothing when STR is NULL.
    STR must not point into BLK's own buffer. **/
#define StringCat(BLK, STR)                                                    \
  do {                                                                         \
    const char *const str__ = (STR);                                           \
    if (str__ != NULL) {                                                       \
      const size_t size__ = strlen(str__);                                     \
      StringMemcat(BLK, str__, size__);                                        \
    }                                                                          \
  } while (0)

/** Append at most SIZE leading bytes of the C string STR. It does nothing when
    STR is NULL. STR must not point into BLK's own buffer. **/
#define StringCatN(BLK, STR, SIZE)                                             \
  do {                                                                         \
    const char *str__ = (STR);                                                 \
    const size_t usize__ = (SIZE);                                             \
    if (str__ != NULL) {                                                       \
      size_t size__ = strlen(str__);                                           \
      if (size__ > usize__) {                                                  \
        size__ = usize__;                                                      \
      }                                                                        \
      StringMemcat(BLK, str__, size__);                                        \
    }                                                                          \
  } while (0)

/** Replace the content with at most SIZE leading bytes of the C string STR, or
    with "" when STR is NULL. STR must not point into BLK's own buffer. **/
#define StringCopyN(BLK, STR, SIZE) StringCopyN_(&(BLK), STR, SIZE)

HTS_STATIC void StringCopyN_(String *blk, const char *str, const size_t usize) {
  blk->length_ = 0;
  if (str != NULL) {
    size_t size = strlen(str);
    if (size > usize) {
      size = usize;
    }
    StringMemcat_(blk, str, size);
  } else {
    StringClear_(blk);
  }
}

/** Replace blk's content with a copy of the String blk2, which must be a
    different String from blk. The copy stops at the first NUL in blk2, so
    content holding NUL bytes needs StringMemcpy. **/
#define StringCopyS(blk, blk2) StringCopyS_(&(blk), &(blk2))

HTS_STATIC void StringCopyS_(String *blk, const String *blk2) {
  StringCopyN_(blk, blk2->buffer_, blk2->length_);
}

/** Replace the content with a copy of the C string STR, or with "" when STR is
    NULL. STR must not point into BLK's own buffer (use StringCopyOverlapped
    when it might). **/
#define StringCopy(BLK, STR) StringCopy_(&(BLK), STR)

HTS_STATIC void StringCopy_(String *blk, const char *str) {
  if (str != NULL) {
    StringMemcpy_(blk, str, strlen(str));
  } else {
    StringClear_(blk);
  }
}

/** Like StringCopy, but STR may point into BLK's own buffer. **/
#define StringCopyOverlapped(BLK, STR)                                         \
  do {                                                                         \
    String s__ = STRING_EMPTY;                                                 \
    StringCopy(s__, STR);                                                      \
    StringCopyS(BLK, s__);                                                     \
    StringFree(s__);                                                           \
  } while (0)

#endif
