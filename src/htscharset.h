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
/* File: Charset conversion functions                           */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTS_CHARSET_DEFH
#define HTS_CHARSET_DEFH

/** Standard includes. **/
#include "htsglobal.h"
#include "httrack-library.h"
#include "htsstrings.h"
#include "htsbuf.h"
#include <stdlib.h>
#include <string.h>
#include "htswin32.h"

/** UCS4 type. **/
typedef unsigned int hts_UCS4;

/** Leading character (ASCII or leading UTF-8 sequence) **/
#define HTS_IS_LEADING_UTF8(C) ((unsigned char)(C) < 0x80 || (unsigned char)(C) >= 0xc0)

/**
 * Convert the string "s" from UTF-8 to charset "charset".
 * Return NULL upon error.
 **/
HTS_OWNED extern char *hts_convertStringFromUTF8(hts_span s,
                                                 const char *charset);

/**
 * Same, but refusing to lose a code point the charset can not represent:
 * NULL is returned then, where hts_convertStringFromUTF8() may hand back a
 * substituted string (Windows substitutes, iconv fails).
 * Return NULL upon error.
 **/
HTS_OWNED extern char *hts_convertStringFromUTF8Strict(hts_span s,
                                                       const char *charset);

/**
 * Convert an UTF-8 string to an IDNA (RFC 3492) string.
 * NULL if a non-ASCII label is bad UTF-8 or has over 59 code points.
 **/
HTS_OWNED extern char *hts_convertStringUTF8ToIDNA(hts_span s);

/**
 * Write the ASCII (IDNA) form of host into dst; dst may overlap host.
 * HTS_FALSE, dst untouched, if it has none or does not fit.
 **/
extern HTS_CHECK_RESULT hts_boolean hts_host_to_ascii(hts_buf dst,
                                                      hts_span host);

/**
 * Convert an IDNA (RFC 3492) string to an UTF-8 string.
 **/
HTS_OWNED extern char *hts_convertStringIDNAToUTF8(hts_span s);

/**
 * Has the given string any IDNA segments ?
 **/
extern HTS_CHECK_RESULT hts_boolean hts_isStringIDNA(hts_span s);

/**
 * Extract the <meta> charset from the HTML in page (HTML5 charset= or legacy
 * http-equiv form), reading real tags only, as a browser does. Returns a
 * malloc'ed string, or NULL if none.
 **/
HTS_OWNED extern char *hts_getCharsetFromMeta(hts_span page);

/* The meta a saved page gets for its HTTP charset, around the label. */
#define HTS_CHARSET_META_OPEN                                                  \
  "<!-- Added by HTTrack --><meta http-equiv=\"content-type\" "                \
  "content=\"text/html;charset="
#define HTS_CHARSET_META_CLOSE "\" /><!-- /Added by HTTrack -->"

/* The kinds of file that can say their own charset. */
typedef enum hts_mark_kind {
  HTS_MARK_HTML,
  HTS_MARK_SCRIPT,
  HTS_MARK_STYLE
} hts_mark_kind;

/* What a copy of body, served with charset and saved with no header, needs so
   that a browser reading it from disk decodes it the same way: the text to
   insert in mark, at byte offset *at. FALSE, with mark empty, when the copy
   needs nothing or no mark is safe. A mark goes before the file's own
   declaration when that names another charset, because HTTP wins. */
extern HTS_CHECK_RESULT hts_boolean hts_charset_mark(hts_mark_kind kind,
                                                     const char *charset,
                                                     hts_span body, size_t *at,
                                                     hts_buf mark);

/* The byte width a charset label names, for the UTF-16 and UTF-32 ones. */
typedef enum hts_wide_label {
  HTS_WIDE_NONE,
  HTS_WIDE_UTF16_BE,
  HTS_WIDE_UTF16_LE,
  HTS_WIDE_UTF32
} hts_wide_label;

/* Which UTF-16 or UTF-32 label is charset, by its Encoding Standard reading
   (plain "utf-16" is little-endian)? charset may be NULL. */
extern hts_wide_label hts_charset_wide_label(const char *charset);

/* A copy of body, a script served in a charset other than UTF-8, converted to
   UTF-8 behind a byte order mark as a browser would decode it, or NULL when it
   needs no change. *failed says a NULL came from an unknown charset or from
   bytes that do not decode in it. */
HTS_OWNED extern char *hts_charset_script_to_utf8(const char *charset,
                                                  hts_span body,
                                                  hts_boolean *failed);

/**
 * Is the given string an ASCII string ?
 **/
extern HTS_CHECK_RESULT hts_boolean hts_isStringAscii(hts_span s);

/**
 * Is the given string valid UTF-8 ? Strict RFC 3629: overlong forms,
 * surrogates, codepoints above U+10FFFF and 5/6-byte sequences are rejected.
 **/
extern HTS_CHECK_RESULT hts_boolean hts_isStringUTF8(hts_span s);

/**
 * Is the given charset the UTF-8 charset ?
 **/
extern int hts_isCharsetUTF8(const char *charset);

/**
 * Get an UTF-8 string length in characters.
 **/
extern size_t hts_stringLengthUTF8(const char *s);

/**
 * Copy the string src into dest, clipping to what fits and not truncating
 * UTF-8 sequences. dest.size must not be 0.
 * Returns the number of bytes copied, not including the terminating \0.
 **/
extern size_t hts_copyStringUTF8(hts_buf dest, const char *src);

/**
 * Append at most 'nBytes' bytes of the string src to the string in dest,
 * clipping to what fits and not truncating UTF-8 sequences.
 * Returns the number of bytes appended, not including the terminating \0.
 **/
extern size_t hts_appendStringUTF8(hts_buf dest, const char *src,
                                   size_t nBytes);

/**
 * Convert an UTF-8 string into an Unicode string (0-terminated).
 * Each byte that hts_isStringUTF8() would refuse becomes one U+FFFD.
 **/
HTS_OWNED extern hts_UCS4 *hts_convertUTF8StringToUCS4(hts_span s,
                                                       size_t *nChars);

/**
 * Convert an Unicode string into an UTF-8 string.
 **/
HTS_OWNED extern char *hts_convertUCS4StringToUTF8(const hts_UCS4 *s,
                                                   size_t nChars);

/**
 * Write the Unicode character 'uc' in 'dest', keeping one byte free.
 * Return the number of bytes written, or 0 upon error, a surrogate or a
 * code point above U+10FFFF.
 * Note: does not \0-terminate the destination buffer.
 **/
extern size_t hts_writeUTF8(hts_UCS4 uc, hts_buf dest);

/**
 * Read the next Unicode character within 'src' and, upon
 * successful reading, return the number of bytes read and place the
 * character is 'puc'.
 * Return 0 for a sequence hts_isStringUTF8() refuses.
 **/
extern size_t hts_readUTF8(hts_span src, hts_UCS4 *puc);

/**
 * Given the first UTF-8 sequence character, get the total number of
 * characters in the sequence (1 for ASCII).
 * Return 0 when it cannot start a valid sequence (C0, C1, F5..FF included).
 **/
extern size_t hts_getUTF8SequenceLength(const char lead);

/* Consume one code point or non-UTF-8 byte from the non-empty *rest. Return
   how a case-folding file system reads it: ASCII, a Latin-1 letter lowercased
   and decomposed, "" if dropped, else as is. */
hts_span hts_fsfold_next(hts_span *rest);

/* Return how many bytes at the start of s read as the ASCII name through
   hts_fsfold_next(), case-insensitively, or 0 if s does not begin with it.
   Dropped code points after the name are left out of the count. */
size_t hts_fsfold_prefix(hts_span s, hts_span name);

/* Append s to out as a quoted JSON string. Byte sequences that are not valid
   UTF-8 become U+FFFD, so a legacy-charset URL still gives parseable JSON. */
extern void hts_json_string(String *out, const char *s);

/* Append ,"name":"value" to out, or nothing when value is NULL or empty. */
void hts_json_field_string(String *out, const char *name, const char *value);

/* Append ,"name":value to out. */
void hts_json_field_number(String *out, const char *name, LLint value);

/** WIN32 specific functions. **/
#ifdef _WIN32
/**
 * Convert UTF-8 to WCHAR.
 * This function is WIN32 specific.
 **/
HTS_OWNED extern LPWSTR hts_convertUTF8StringToUCS2(hts_span s, int *pwsize);

/**
 * Convert from WCHAR.
 * This function is WIN32 specific.
 **/
HTS_OWNED extern char *hts_convertUCS2StringToUTF8(LPWSTR woutput, int wsize);

/**
 * Convert a UTF-8 path to UCS-2 for the wide file APIs, with a \\?\ prefix
 * above MAX_PATH (#133). Internal and WIN32 only. The caller frees it.
 **/
HTS_OWNED extern LPWSTR hts_pathToUCS2(const char *path);

#endif

#endif
