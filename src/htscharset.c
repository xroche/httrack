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

#include "htscharset.h"
#ifdef _WIN32
#include <shellapi.h>
#endif
#include "htsbase.h"
#include "punycode.h"
#include "htssafe.h"
#include "htsckd.h"
#include "htsurlport.h"
#include "htstag.h"
#include "htsarrays.h"

#include <stdint.h>
#include <stdarg.h>

hts_boolean hts_isStringAscii(hts_span s) {
  size_t i;

  for (i = 0; i < s.len; i++) {
    const unsigned char c = (const unsigned char) s.p[i];

    if (c >= 0x80) {
      return HTS_FALSE;
    }
  }
  return HTS_TRUE;
}

#define IS_ALNUM(C) ( ((C) >= 'A' && (C) <= 'Z') || ((C) >= 'a' && (C) <= 'z') || ((C) >= '0' && (C) <= '9') )
#define CHAR_LOWER(C) lochar(C)

static hts_boolean hts_equalsAlphanum(const char *a, const char *b) {
  size_t i, j;
  for(i = 0, j = 0;; i++, j++) {
    /* Skip non-alnum */
    for(; a[i] != '\0' && !IS_ALNUM(a[i]); i++) ;
    for(; b[j] != '\0' && !IS_ALNUM(b[j]); j++) ;
    /* Compare */
    if (CHAR_LOWER(a[i]) != CHAR_LOWER(b[j])) {
      break;
    }
    /* End of string ? (note: a[i] == b[j]) */
    else if (a[i] == '\0') {
      return HTS_TRUE;
    }
  }
  return HTS_FALSE;
}
#undef IS_ALNUM
#undef CHAR_LOWER

#ifdef _WIN32

typedef struct wincodepage_t wincodepage_t;
struct wincodepage_t {
  UINT codepage;
  const char *name;
};

/* See <http://msdn.microsoft.com/en-us/library/windows/desktop/dd317756%28v=vs.85%29.aspx> */
static const wincodepage_t codepages[] = {
  {37, "ibm037"},
  {437, "ibm437"},
  {500, "ibm500"},
  {708, "asmo-708"},
  {720, "dos-720"},
  {737, "ibm737"},
  {775, "ibm775"},
  {850, "ibm850"},
  {852, "ibm852"},
  {855, "ibm855"},
  {857, "ibm857"},
  {858, "ibm00858"},
  {860, "ibm860"},
  {861, "ibm861"},
  {862, "dos-862"},
  {863, "ibm863"},
  {864, "ibm864"},
  {865, "ibm865"},
  {866, "cp866"},
  {869, "ibm869"},
  {870, "ibm870"},
  {874, "windows-874"},
  {875, "cp875"},
  {932, "shift_jis"},
  {936, "gb2312"},
  {949, "ks_c_5601-1987"},
  {950, "big5"},
  {1026, "ibm1026"},
  {1047, "ibm01047"},
  {1140, "ibm01140"},
  {1141, "ibm01141"},
  {1142, "ibm01142"},
  {1143, "ibm01143"},
  {1144, "ibm01144"},
  {1145, "ibm01145"},
  {1146, "ibm01146"},
  {1147, "ibm01147"},
  {1148, "ibm01148"},
  {1149, "ibm01149"},
  {1200, "utf-16"},
  {1201, "unicodefffe"},
  {1250, "windows-1250"},
  {1251, "windows-1251"},
  {1252, "windows-1252"},
  {1253, "windows-1253"},
  {1254, "windows-1254"},
  {1255, "windows-1255"},
  {1256, "windows-1256"},
  {1257, "windows-1257"},
  {1258, "windows-1258"},
  {1361, "johab"},
  {10000, "macintosh"},
  {10001, "x-mac-japanese"},
  {10002, "x-mac-chinesetrad"},
  {10003, "x-mac-korean"},
  {10004, "x-mac-arabic"},
  {10005, "x-mac-hebrew"},
  {10006, "x-mac-greek"},
  {10007, "x-mac-cyrillic"},
  {10008, "x-mac-chinesesimp"},
  {10010, "x-mac-romanian"},
  {10017, "x-mac-ukrainian"},
  {10021, "x-mac-thai"},
  {10029, "x-mac-ce"},
  {10079, "x-mac-icelandic"},
  {10081, "x-mac-turkish"},
  {10082, "x-mac-croatian"},
  {12000, "utf-32"},
  {12001, "utf-32be"},
  {20000, "x-chinese_cns"},
  {20001, "x-cp20001"},
  {20002, "x_chinese-eten"},
  {20003, "x-cp20003"},
  {20004, "x-cp20004"},
  {20005, "x-cp20005"},
  {20105, "x-ia5"},
  {20106, "x-ia5-german"},
  {20107, "x-ia5-swedish"},
  {20108, "x-ia5-norwegian"},
  {20127, "us-ascii"},
  {20261, "x-cp20261"},
  {20269, "x-cp20269"},
  {20273, "ibm273"},
  {20277, "ibm277"},
  {20278, "ibm278"},
  {20280, "ibm280"},
  {20284, "ibm284"},
  {20285, "ibm285"},
  {20290, "ibm290"},
  {20297, "ibm297"},
  {20420, "ibm420"},
  {20423, "ibm423"},
  {20424, "ibm424"},
  {20833, "x-ebcdic-koreanextended"},
  {20838, "ibm-thai"},
  {20866, "koi8-r"},
  {20871, "ibm871"},
  {20880, "ibm880"},
  {20905, "ibm905"},
  {20924, "ibm00924"},
  {20932, "euc-jp"},
  {20936, "x-cp20936"},
  {20949, "x-cp20949"},
  {21025, "cp1025"},
  {21866, "koi8-u"},
  {28591, "iso-8859-1"},
  {28592, "iso-8859-2"},
  {28593, "iso-8859-3"},
  {28594, "iso-8859-4"},
  {28595, "iso-8859-5"},
  {28596, "iso-8859-6"},
  {28597, "iso-8859-7"},
  {28598, "iso-8859-8"},
  {28599, "iso-8859-9"},
  {28603, "iso-8859-13"},
  {28605, "iso-8859-15"},
  {29001, "x-europa"},
  {38598, "iso-8859-8-i"},
  {50220, "iso-2022-jp"},
  {50221, "csiso2022jp"},
  {50222, "iso-2022-jp"},
  {50225, "iso-2022-kr"},
  {50227, "x-cp50227"},
  {50229, "iso-2022-cn"},
  {51932, "euc-jp"},
  {51936, "euc-cn"},
  {51949, "euc-kr"},
  {52936, "hz-gb-2312"},
  {54936, "gb18030"},
  {57002, "x-iscii-de"},
  {57003, "x-iscii-be"},
  {57004, "x-iscii-ta"},
  {57005, "x-iscii-te"},
  {57006, "x-iscii-as"},
  {57007, "x-iscii-or"},
  {57008, "x-iscii-ka"},
  {57009, "x-iscii-ma"},
  {57010, "x-iscii-gu"},
  {57011, "x-iscii-pa"},
  {65000, "utf-7"},
  {65001, "utf-8"},
  {0, NULL}
};

/* Get a Windows codepage, by its name. Return 0 upon error. */
UINT hts_getCodepage(const char *name) {
  int id;

  for(id = 0; codepages[id].name != NULL; id++) {
    /* Compare the two strings, lowercase and alphanum only (ISO88591 == iso-8859-1) */
    if (hts_equalsAlphanum(name, codepages[id].name)) {
      return codepages[id].codepage;
    }
  }

  /* Not found */
  return 0;
}

LPWSTR hts_convertStringToUCS2(hts_span s, UINT cp, int *pwsize) {
  const int size = (int) s.len;
  /* Size in wide chars of the output */
  const int wsize = MultiByteToWideChar(cp, 0, (LPCSTR) s.p, size, NULL, 0);

  if (wsize > 0) {
    LPSTR uoutput = NULL;
    LPWSTR woutput = calloct((size_t) wsize + 1, sizeof(WCHAR));

    if (woutput != NULL && MultiByteToWideChar(cp, 0, (LPCSTR) s.p, size,
                                               woutput, wsize) == wsize) {
      const int usize =
        WideCharToMultiByte(CP_UTF8, 0, woutput, wsize, NULL, 0, NULL, FALSE);
      if (usize > 0) {
        woutput[wsize] = 0x0;
        if (pwsize != NULL)
          *pwsize = wsize;
        return woutput;
      }
    }
    freet(woutput);
  }
  return NULL;
}

LPWSTR hts_convertUTF8StringToUCS2(hts_span s, int *pwsize) {
  return hts_convertStringToUCS2(s, CP_UTF8, pwsize);
}

/* WideCharToMultiByte rejects lpUsedDefaultChar and dwFlags on the Unicode,
   ISO-2022, HZ, GB18030 and ISCII codepages, so substitutions go unseen. */
static hts_boolean cp_reports_default_char(UINT cp) {
  if (cp == 42 /* CP_SYMBOL */ || cp == CP_UTF7 || cp == CP_UTF8 ||
      cp == 52936 || cp == 54936 || (cp >= 50220 && cp <= 50229) ||
      (cp >= 57002 && cp <= 57011)) {
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* When plossy is non-NULL, *plossy reports that the codepage lacked a character
   and a substitute was emitted for it. */
static char *hts_convertUCS2StringToCPEx(LPWSTR woutput, int wsize, UINT cp,
                                         hts_boolean *plossy) {
  /* Best-fit maps U+00A5 to CP932's backslash, usedDefault unset. */
  const DWORD flags = cp_reports_default_char(cp) ? WC_NO_BEST_FIT_CHARS : 0;
  /* U+00B5 sizes 1 on CP932, best-fit needs 2: size for the larger pass. */
  const int bsize =
      WideCharToMultiByte(cp, 0, woutput, wsize, NULL, 0, NULL, NULL);
  const int fsize = flags != 0 ? WideCharToMultiByte(cp, flags, woutput, wsize,
                                                     NULL, 0, NULL, NULL)
                               : bsize;
  const int usize = bsize > fsize ? bsize : fsize;

  if (plossy != NULL) {
    *plossy = HTS_FALSE;
  }
  if (usize > 0) {
    char *uoutput = malloct(((size_t) usize + 1) * sizeof(char));

    if (uoutput != NULL) {
      BOOL usedDefault = FALSE;
      LPBOOL const pUsedDefault =
          plossy != NULL && cp_reports_default_char(cp) ? &usedDefault : NULL;

      const int n = WideCharToMultiByte(cp, flags, woutput, wsize, uoutput,
                                        usize, NULL, pUsedDefault);

      /* usize only bounds the result, and n is the length written */
      if (n > 0 && n <= usize) {
        uoutput[n] = '\0';
        if (plossy != NULL && usedDefault) {
          *plossy = HTS_TRUE;
        }
        return uoutput;
      } else {
        freet(uoutput);
      }
    }
  }
  return NULL;
}

char *hts_convertUCS2StringToCP(LPWSTR woutput, int wsize, UINT cp) {
  return hts_convertUCS2StringToCPEx(woutput, wsize, cp, NULL);
}

char *hts_convertUCS2StringToUTF8(LPWSTR woutput, int wsize) {
  return hts_convertUCS2StringToCP(woutput, wsize, CP_UTF8);
}

char *hts_convertStringCPToUTF8(hts_span s, UINT cp) {
  /* Empty string ? */
  if (s.len == 0) {
    return hts_span_dup(s);
  }
  /* Already UTF-8 ? */
  if (cp == CP_UTF8 || hts_isStringAscii(s)) {
    return hts_span_dup(s);
  }
  /* Other (valid) charset */
  else if (cp != 0) {
    /* Size in wide chars of the output */
    int wsize;
    LPWSTR woutput = hts_convertStringToUCS2(s, cp, &wsize);

    if (woutput != NULL) {
      char *const uoutput = hts_convertUCS2StringToUTF8(woutput, wsize);

      freet(woutput);
      return uoutput;
    }
  }

  /* Error, charset not found! */
  return NULL;
}

static char *hts_convertStringCPFromUTF8Ex(hts_span s, UINT cp,
                                           hts_boolean *plossy) {
  if (plossy != NULL) {
    *plossy = HTS_FALSE;
  }
  /* Empty string ? */
  if (s.len == 0) {
    return hts_span_dup(s);
  }
  /* Already UTF-8 ? */
  if (cp == CP_UTF8 || hts_isStringAscii(s)) {
    return hts_span_dup(s);
  }
  /* Other (valid) charset */
  else if (cp != 0) {
    /* Size in wide chars of the output */
    int wsize;
    LPWSTR woutput = hts_convertStringToUCS2(s, CP_UTF8, &wsize);

    if (woutput != NULL) {
      char *const uoutput =
          hts_convertUCS2StringToCPEx(woutput, wsize, cp, plossy);

      freet(woutput);
      return uoutput;
    }
  }

  /* Error, charset not found! */
  return NULL;
}

char *hts_convertStringCPFromUTF8(hts_span s, UINT cp) {
  return hts_convertStringCPFromUTF8Ex(s, cp, NULL);
}

static char *convert_span_to_utf8(hts_span s, const char *charset) {
  return hts_convertStringCPToUTF8(s, hts_getCodepage(charset));
}

char *hts_convertStringFromUTF8(hts_span s, const char *charset) {
  const UINT cp = hts_getCodepage(charset);

  return hts_convertStringCPFromUTF8(s, cp);
}

char *hts_convertStringFromUTF8Strict(hts_span s, const char *charset) {
  hts_boolean lossy = HTS_FALSE;
  char *out =
      hts_convertStringCPFromUTF8Ex(s, hts_getCodepage(charset), &lossy);

  if (lossy) {
    freet(out);
    return NULL;
  }
  return out;
}

HTSEXT_API char *hts_convertStringSystemToUTF8(const char *s, size_t size) {
  return hts_convertStringCPToUTF8(hts_span_at(s, size), GetACP());
}

HTSEXT_API char *hts_convertStringUTF8ToSystem(const char *s, size_t size) {
  return hts_convertStringCPFromUTF8(hts_span_at(s, size), GetACP());
}

HTSEXT_API void hts_argv_utf8(int *pargc, char ***pargv) {
  int wargc = 0;
  LPWSTR *const wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
  char **argv;
  int i;

  // On any failure keep the CRT's ANSI argv: lossy, but never half-converted.
  if (wargv == NULL)
    return;
  if (wargc <= 0 ||
      (argv = calloct((size_t) wargc + 1, sizeof(char *))) == NULL) {
    LocalFree(wargv);
    return;
  }
  for (i = 0; i < wargc; i++) {
    const int wsize = (int) wcslen(wargv[i]);

    // hts_convertUCS2StringToUTF8() returns NULL on an empty string
    argv[i] =
        wsize != 0 ? hts_convertUCS2StringToUTF8(wargv[i], wsize) : strdupt("");
    if (argv[i] == NULL) {
      while (i-- != 0)
        freet(argv[i]);
      freet(argv);
      LocalFree(wargv);
      return;
    }
  }
  argv[wargc] = NULL; // callers may rely on argv[argc] == NULL
  LocalFree(wargv);
  *pargc = wargc;
  *pargv = argv; // never freed: argv lives for the process
}

#else

#include <errno.h>

#if ( defined(HTS_USEICONV) && ( HTS_USEICONV == 0 ) )
#define DISABLE_ICONV
#endif

#ifndef DISABLE_ICONV
#include <iconv.h>
#else
#include "htscodepages.h"

/* The tables are keyed "cp1252", but IANA, HTTP headers and <meta charset>
   spell the same codepages "windows-1252" and "IBM850". */
static int hts_equalsCodepageName(const char *table_name, const char *label) {
  static const char *const prefixes[] = {"windows", "ibm", NULL};
  size_t p, i;

#define LOWER(C) lochar(C)
  if (hts_equalsAlphanum(table_name, label)) {
    return 1;
  }
  if (LOWER(table_name[0]) != 'c' || LOWER(table_name[1]) != 'p') {
    return 0;
  }
  /* "cp" then whatever followed the prefix; hts_equalsAlphanum drops the
     separator, so "windows-1252" and "windows1252" both reach "cp1252". */
  for (p = 0; prefixes[p] != NULL; p++) {
    for (i = 0; prefixes[p][i] != '\0' && LOWER(label[i]) == prefixes[p][i];
         i++)
      ;
    if (prefixes[p][i] == '\0' &&
        hts_equalsAlphanum(&table_name[2], &label[i])) {
      return 1;
    }
  }
#undef LOWER
  return 0;
}

/* Decode s from a codepage to a NUL-terminated UTF-8 string, or NULL when no
   table names that codepage. */
static char *hts_codepageToUTF8(const char *codepage, hts_span s) {
  size_t i, j, k, capa;
  char *dest;

  for (i = 0; table_mappings[i].name != NULL &&
              !hts_equalsCodepageName(table_mappings[i].name, codepage);
       i++)
    ;
  if (table_mappings[i].name == NULL) {
    return NULL;
  }

#define MAX_UTF 8
  /* Allocated before the loop: an empty input writes the terminator too. */
  capa = 16;
  dest = malloct(capa);
  if (dest == NULL) {
    return NULL;
  }
  for (j = 0, k = 0; j < s.len; j++) {
    const unsigned char c = (unsigned char) s.p[j];
    const hts_UCS4 uc = table_mappings[i].table[c];
    const size_t max = k + MAX_UTF;

    /* Room for the code point and for the terminator past it. */
    if (capa <= max) {
      char *grown;
      /* From a non-zero floor: doubling a zero capacity never progresses. */
      size_t want = capa > 16 ? capa : 16;

      while (want <= max) {
        if (want > (size_t) -1 / 2) {
          freet(dest);
          return NULL;
        }
        want <<= 1;
      }
      grown = realloct(dest, want);
      if (grown == NULL) {
        freet(dest);
        return NULL;
      }
      dest = grown;
      capa = want;
    }
    k += hts_writeUTF8(uc, hts_buf_at(&dest[k], MAX_UTF));
    assertf(k < capa);
  }
  dest[k] = '\0';
  return dest;
#undef MAX_UTF
}
#endif

static char *hts_convertStringCharset(hts_span s, const char *to,
                                      const char *from) {
  /* Empty string ? */
  if (s.len == 0) {
    return strdupt("");
  }
  /* Already on correct charset ? */
  if (hts_equalsAlphanum(from, to)) {
    return hts_span_dup(s);
  }
#ifndef DISABLE_ICONV
  /* Find codepage */
  else {
    const iconv_t cp = iconv_open(to, from);

    if (cp != (iconv_t) - 1) {
      char *inbuf = (char *) (uintptr_t) s.p; /* ugly iconv api, sheesh */
      size_t inbytesleft = s.len;
      size_t outbufCapa = 0;
      char *outbuf = NULL;
      size_t outbytesleft = 0;
      size_t finalSize;

      /* Initial size to around the string size */
      for (outbufCapa = 16; outbufCapa < s.len + 1; outbufCapa *= 2)
        ;
      outbuf = malloct(outbufCapa);
      outbytesleft = outbufCapa;

      /* Convert, then flush what a stateful codepage held back. */
      while (outbuf != NULL) {
        const size_t offset = outbufCapa - outbytesleft;
        char *outbufCurrent = outbuf + offset;
        const hts_boolean flushing = inbytesleft == 0;
        const size_t ret =
            flushing ? iconv(cp, NULL, NULL, &outbufCurrent, &outbytesleft)
                     : iconv(cp, &inbuf, &inbytesleft, &outbufCurrent,
                             &outbytesleft);
        if (ret != (size_t) -1) {
          if (flushing) {
            break;
          }
        } else {
          if (errno == E2BIG) {
            const size_t used = outbufCapa - outbytesleft;
            char *grown;

            /* Reached from an exported entry point, which answers NULL rather
               than taking its embedder down. */
            grown = hts_ckd_mul(&outbufCapa, outbufCapa, 2)
                        ? NULL
                        : realloct(outbuf, outbufCapa);
            if (grown == NULL) {
              freet(outbuf);
              break;
            }
            outbuf = grown;
            outbytesleft = outbufCapa - used;
          } else {
            freet(outbuf);
            outbuf = NULL;
            break;
          }
        }
      }

      /* Final size ? */
      finalSize = outbufCapa - outbytesleft;

      /* Terminating \0 */
      if (outbuf != NULL && finalSize + 1 >= outbufCapa) {
        char *const grown = realloct(outbuf, finalSize + 1);

        if (grown == NULL) {
          freet(outbuf);
        } else {
          outbuf = grown;
        }
      }
      if (outbuf != NULL)
        outbuf[finalSize] = '\0';

      /* Close codepage */
      iconv_close(cp);

      /* Return result (may be NULL) */
      return outbuf;
    }
  }
#else
  /* Limited codepage decoding support only. */
  if (hts_isCharsetUTF8(to)) {
    return hts_codepageToUTF8(from, s);
  }
#endif

  /* Error, charset not found! */
  return NULL;
}

static char *convert_span_to_utf8(hts_span in, const char *charset) {
  /* Empty string ? */
  if (in.len == 0) {
    return strdupt("");
  }
  /* Already UTF-8 ? */
  if (hts_isCharsetUTF8(charset) || hts_isStringAscii(in)) {
    return hts_span_dup(in);
  }
  /* Find codepage */
  else {
    return hts_convertStringCharset(in, "utf-8", charset);
  }
}

char *hts_convertStringFromUTF8(hts_span s, const char *charset) {
  /* Empty string ? */
  if (s.len == 0) {
    return strdupt("");
  }
  /* Already UTF-8 ? */
  if (hts_isCharsetUTF8(charset) || hts_isStringAscii(s)) {
    return hts_span_dup(s);
  }
  /* Find codepage */
  else {
    return hts_convertStringCharset(s, charset, "utf-8");
  }
}

char *hts_convertStringFromUTF8Strict(hts_span s, const char *charset) {
  /* No transliteration is requested of iconv, so an unrepresentable code point
     already fails the conversion outright. */
  return hts_convertStringFromUTF8(s, charset);
}

#endif

HTSEXT_API char *hts_convertStringToUTF8(const char *s, size_t size,
                                         const char *charset) {
  return convert_span_to_utf8(hts_span_at(s, size), charset);
}

static int is_html_space_or_equal(char c) {
  return hts_is_html_space(c) || c == '=';
}

static int is_html_space_or_equal_or_quote(char c) {
  return is_html_space_or_equal(c) || c == '"' || c == '\'';
}

size_t hts_stringLengthUTF8(const char *s) {
  const unsigned char *const bytes = (const unsigned char *) s;
  size_t i, len;

  for(i = 0, len = 0; bytes[i] != '\0'; i++) {
    const unsigned char c = bytes[i];

    if (HTS_IS_LEADING_UTF8(c)) {       /* ASCII or leading byte */
      len++;
    }
  }
  return len;
}

size_t hts_copyStringUTF8(hts_buf dest, const char *src) {
  const unsigned char *const bytes = (const unsigned char *) src;
  size_t i;

  assertf(dest.size != 0);
  for (i = 0; i < dest.size - 1 && bytes[i] != '\0'; i++)
    ;
  // never end inside a UTF-8 sequence (a NUL counts as a leading byte)
  while (i > 0 && !HTS_IS_LEADING_UTF8(bytes[i]))
    i--;
  memcpy(dest.p, src, i);
  dest.p[i] = '\0';

  return i;
}

size_t hts_appendStringUTF8(hts_buf dest, const char *src, size_t nBytes) {
  hts_buf tail = hts_buf_skip(dest, strlen(dest.p));

  if (nBytes < tail.size - 1)
    tail.size = nBytes + 1;
  return hts_copyStringUTF8(tail, src);
}

int hts_isCharsetUTF8(const char *charset) {
  return charset != NULL && (hts_strcasecmp(charset, "utf-8") == 0 ||
                             hts_strcasecmp(charset, "utf8") == 0);
}

/* Extract X from a "text/html; charset=X" content= attribute value. */
static char *charset_from_content(hts_span content) {
  const char *const s = content.p;
  const size_t len = content.len;
  size_t i;

  for (i = 0; i + 7 < len; i++) {
    if ((i == 0 || hts_is_html_space(s[i - 1]) || s[i - 1] == ';') &&
        hts_strncasecmp(&s[i], "charset", 7) == 0 &&
        is_html_space_or_equal(s[i + 7])) {
      size_t j, val;

      for (j = i + 7; j < len && is_html_space_or_equal_or_quote(s[j]); j++)
        ;
      for (val = j; j < len && s[j] != '"' && s[j] != '\'' && s[j] != ';' &&
                    !hts_is_html_space(s[j]);
           j++)
        ;
      if (j != val) {
        return hts_span_dup(hts_span_at(&s[val], j - val));
      }
    }
  }
  return NULL;
}

/* The charset a <meta> start tag declares, or NULL. The raw value is kept,
   and an unquoted one loses a trailing '/' as it did before "/>". */
static char *meta_tag_charset(const hts_tag *tag) {
  hts_tag_attr attr, content;

  if (hts_tag_find(tag, "charset", &attr)) {
    hts_span v = attr.value;

    if (attr.quote == HTS_TAG_BARE && v.len != 0 && v.p[v.len - 1] == '/')
      v.len--;
    return v.len != 0 ? hts_span_dup(v) : NULL;
  }
  if (hts_tag_find(tag, "http-equiv", &attr) &&
      hts_span_eq_ci(attr.value, hts_span_of("content-type")) &&
      hts_tag_find(tag, "content", &content) && content.value.len != 0) {
    return charset_from_content(content.value);
  }
  return NULL;
}

char *hts_getCharsetFromMeta(hts_span page) {
  /* elements whose content is text until their end tag, not markup */
  static const char *const text_elements[] = {"script",   "style",    "title",
                                              "textarea", "xmp",      "iframe",
                                              "noembed",  "noframes", NULL};
  const char *const end = page.p + page.len;
  hts_tag_page walk = hts_tag_page_of(page);
  const char *p = page.p;

  /* HTML5 <meta charset=X> or legacy
     <meta http-equiv="Content-Type" content="text/html; charset=X">; first
     resolvable tag wins. It has to be a real tag, as a browser sees it: the
     bytes "<meta " in a comment, in a quoted attribute of another tag or in
     the text of a script are content, and content can come from someone
     other than the page's author. */
  while (p < end && (p = memchr(p, '<', (size_t) (end - p))) != NULL) {
    hts_tag tag;
    size_t i;

    if (!hts_tag_read(&walk, p, &tag)) {
      p++;
      continue;
    }
    /* an unclosed tag or comment swallows the rest of the page */
    if (tag.cut)
      break;
    p = tag.all.p + tag.all.len;
    if (tag.kind != HTS_TAG_START)
      continue;
    if (hts_tag_is(&tag, "meta")) {
      char *const s = meta_tag_charset(&tag);

      if (s != NULL)
        return s;
    } else if (hts_tag_is(&tag, "plaintext")) {
      break; /* the rest of the page is text */
    }
    for (i = 0; text_elements[i] != NULL; i++) {
      if (hts_tag_is(&tag, text_elements[i])) {
        const hts_span body = hts_span_between(p, end);
        const size_t off = hts_tag_body_end(body, text_elements[i]);

        p = off < body.len ? p + off : end;
        break;
      }
    }
  }
  return NULL;
}

/* Could a browser that guesses the charset of s get it wrong? Not when it is
   7-bit with no ESC, which ISO-2022 shifts begin with. */
static hts_boolean charset_guess_matters(hts_span s) {
  size_t i;

  for (i = 0; i < s.len; i++) {
    const unsigned char c = (const unsigned char) s.p[i];

    if (c >= 0x80 || c == 0x1b)
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Is the label made only of the characters encoding names use? */
static hts_boolean charset_label_plain(const char *label) {
  const char *p;

  for (p = label; *p != '\0'; p++) {
    if (!hts_isalnum((unsigned char) *p) && strchr("-_.:+", *p) == NULL)
      return HTS_FALSE;
  }
  return p != label;
}

/* Return where the comment or declaration at i ends, as a tokenizer reads it,
   or 0 when i starts something else or one that never ends. */
static size_t html_skip_inert(hts_span s, size_t i) {
  const char *const p = s.p;
  size_t j;

  if (s.len - i >= 4 && memcmp(&p[i], "<!--", 4) == 0) {
    j = i + 4;
    /* "<!-->" and "<!--->" end at once */
    if (j < s.len && p[j] == '>')
      return j + 1;
    if (s.len - j >= 2 && p[j] == '-' && p[j + 1] == '>')
      return j + 2;
    for (; s.len - j >= 3; j++) {
      if (p[j] == '-' && p[j + 1] == '-') {
        if (p[j + 2] == '>')
          return j + 3;
        if (s.len - j >= 4 && p[j + 2] == '!' && p[j + 3] == '>')
          return j + 4;
      }
    }
    return 0;
  }
  /* a doctype, or a bogus comment such as <?xml ...?>: the first '>' ends it */
  if (s.len - i >= 2 && p[i] == '<' && (p[i + 1] == '!' || p[i + 1] == '?')) {
    for (j = i + 2; j < s.len; j++) {
      if (p[j] == '>')
        return j + 1;
    }
  }
  return 0;
}

/* A browser looks for a meta charset in the first bytes of a page only. */
#define HTML_PRESCAN_SIZE 1024

/* Store in *at where a meta of size room goes in an HTML page: where its
   content starts, past white space, comments and declarations, so that the
   doctype stays first. When that is past the prescan window, the meta goes
   right after the last declaration instead, before the comments. FALSE when
   the page has no content. */
static hts_boolean html_mark_position(hts_span s, size_t room, size_t *at) {
  size_t i = 0, decl_end = 0;

  for (;;) {
    size_t next;

    while (i < s.len && hts_is_html_space(s.p[i]))
      i++;
    if (i == s.len)
      return HTS_FALSE;
    next = html_skip_inert(s, i);
    if (next == 0)
      break;
    if (!hts_span_starts_with(hts_span_skip(s, i), hts_span_of("<!--")))
      decl_end = next;
    i = next;
  }
  *at =
      room <= HTML_PRESCAN_SIZE && i <= HTML_PRESCAN_SIZE - room ? i : decl_end;
  return HTS_TRUE;
}

hts_wide_label hts_charset_wide_label(const char *charset) {
  /* the two big-endian UTF-16 labels, the other UTF-16 ones, then UTF-32 */
  static const char *const labels[] = {
      "utf-16be",        "unicodefffe", "utf-16le", "utf-16",
      "unicode",         "unicodefeff", "ucs-2",    "csunicode",
      "iso-10646-ucs-2", "utf-32",      "utf-32be", "utf-32le",
      "ucs-4",           NULL};
  const int i =
      charset != NULL ? hts_span_index_ci(hts_span_of(charset), labels) : -1;

  return i < 0   ? HTS_WIDE_NONE
         : i < 2 ? HTS_WIDE_UTF16_BE
         : i < 9 ? HTS_WIDE_UTF16_LE
                 : HTS_WIDE_UTF32;
}

/* Would a copy of body, served in charset, need a mark? Not when the label
   cannot be written safely, nothing can be misread, the label is UTF-16 or
   UTF-32, or a byte order mark already decides the encoding. */
static hts_boolean charset_mark_applies(const char *charset, hts_span body) {
  return charset_label_plain(charset) &&
         hts_charset_wide_label(charset) == HTS_WIDE_NONE &&
         charset_guess_matters(body) &&
         !hts_span_starts_with(body, hts_span_of("\xef\xbb\xbf")) &&
         !hts_span_starts_with(body, hts_span_of("\xfe\xff")) &&
         !hts_span_starts_with(body, hts_span_of("\xff\xfe")) &&
         !hts_span_starts_with(body, hts_span_at("\0\0\xfe\xff", 4));
}

/* Does the style sheet begin with an @charset rule naming charset? */
static hts_boolean css_declares(hts_span body, const char *charset) {
  static const char rule[] = "@charset \"";
  const hts_span rest = hts_span_skip(body, sizeof(rule) - 1);
  const size_t end = hts_span_find(rest, '"');
  char label[64];

  if (!hts_span_starts_with(body, hts_span_of(rule)) || end == rest.len ||
      end >= sizeof(label))
    return HTS_FALSE;
  memcpy(label, rest.p, end);
  label[end] = '\0';
  return hts_equalsAlphanum(label, charset);
}

hts_boolean hts_charset_mark(hts_mark_kind kind, const char *charset,
                             hts_span body, size_t *at, hts_buf mark) {
  hts_boolean ok = HTS_FALSE;

  hts_buf_cpy(mark, "");
  *at = 0;
  if (!charset_mark_applies(charset, body))
    return HTS_FALSE;
  /* HTTP wins over the file's own declaration, so a different one is
     overridden by ours, placed first */
  switch (kind) {
  case HTS_MARK_HTML: {
    char *declared = hts_getCharsetFromMeta(
        hts_span_at(body.p, hts_min_size(body.len, HTML_PRESCAN_SIZE)));
    const hts_boolean same =
        declared != NULL && hts_equalsAlphanum(declared, charset);

    freet(declared);
    ok = !same && hts_buf_try_cpy(mark, HTS_CHARSET_META_OPEN) &&
         hts_buf_try_cat(mark, charset) &&
         hts_buf_try_cat(mark, HTS_CHARSET_META_CLOSE) &&
         html_mark_position(body, strlen(mark.p), at);
    break;
  }
  case HTS_MARK_SCRIPT:
    /* a script can only say UTF-8, with a byte order mark */
    ok = hts_isCharsetUTF8(charset) && hts_buf_try_cpy(mark, "\xef\xbb\xbf");
    break;
  case HTS_MARK_STYLE:
    ok = !css_declares(body, charset) && hts_buf_try_cpy(mark, "@charset \"") &&
         hts_buf_try_cat(mark, charset) && hts_buf_try_cat(mark, "\";");
    break;
  }
  if (!ok) {
    mark.p[0] = '\0';
    *at = 0;
  }
  return ok;
}

/* Return the decoder a browser uses for label, where iconv's differs: WHATWG
   reads Shift_JIS as CP932 (0x5C is a backslash, not a yen sign), Latin-1 as
   windows-1252, EUC-KR as CP949 and GB2312 as GB18030. */
static const char *charset_browser_decoder(const char *label) {
  static const struct {
    const char *label;
    const char *decoder;
  } aliases[] = {
#ifdef _WIN32
      {"shiftjis", "shift_jis"},    {"sjis", "shift_jis"},
      {"windows31j", "shift_jis"},  {"euckr", "ks_c_5601-1987"},
#else
      {"shiftjis", "CP932"},        {"sjis", "CP932"},
      {"windows31j", "CP932"},      {"mskanji", "CP932"},
      {"euckr", "CP949"},
#endif
      {"iso88591", "windows-1252"}, {"latin1", "windows-1252"},
      {"usascii", "windows-1252"},  {"ascii", "windows-1252"},
      {"gb2312", "gb18030"},        {"gbk", "gb18030"},
  };
  size_t i;

  for (i = 0; i < sizeof(aliases) / sizeof(aliases[0]); i++) {
    if (hts_equalsAlphanum(label, aliases[i].label))
      return aliases[i].decoder;
  }
  return label;
}

char *hts_charset_script_to_utf8(const char *charset, hts_span body,
                                 hts_boolean *failed) {
  static const char bom[] = "\xef\xbb\xbf";
  char *utf8, *out;
  size_t len;

  *failed = HTS_FALSE;
  /* the converters pass 7-bit text through, ISO-2022 shifts included */
  if (hts_isCharsetUTF8(charset) || !charset_mark_applies(charset, body) ||
      hts_isStringAscii(body))
    return NULL;
  /* the converted copy is a C string */
  if (memchr(body.p, '\0', body.len) != NULL) {
    *failed = HTS_TRUE;
    return NULL;
  }
  utf8 = convert_span_to_utf8(body, charset_browser_decoder(charset));
  len = utf8 != NULL ? strlen(utf8) : 0;
  out = utf8 != NULL ? malloct(sizeof(bom) + len) : NULL;
  if (out != NULL) {
    memcpy(out, bom, sizeof(bom) - 1);
    memcpy(out + sizeof(bom) - 1, utf8, len + 1);
  }
  freet(utf8);
  *failed = out == NULL;
  return out;
}

/* UTF-8 helpers */

/* Return the strict RFC 3629 length lead starts, or 0. */
static size_t utf8_lead_length(unsigned char lead) {
  if (lead < 0x80)
    return 1;
  if (lead >= 0xc2 && lead <= 0xdf)
    return 2;
  if (lead >= 0xe0 && lead <= 0xef)
    return 3;
  if (lead >= 0xf0 && lead <= 0xf4)
    return 4;
  return 0;
}

/* The one UTF-8 decoder: overlongs, surrogates, > U+10FFFF and truncated
   sequences give 0, else the sequence length. */
static size_t utf8_decode(hts_span src, hts_UCS4 *puc) {
  static const hts_UCS4 min[5] = {0, 0, 0x80, 0x800, 0x10000};
  const unsigned char *const s = (const unsigned char *) src.p;
  const size_t len = src.len != 0 ? utf8_lead_length(s[0]) : 0;
  hts_UCS4 uc;
  size_t k;

  if (len == 0 || src.len < len)
    return 0;
  if (len == 1) {
    *puc = s[0];
    return 1;
  }
  uc = s[0] & (0x7f >> len);
  for (k = 1; k < len; k++) {
    if ((s[k] & 0xc0) != 0x80)
      return 0;
    uc = (uc << 6) | (s[k] & 0x3f);
  }
  if (uc < min[len] || uc > 0x10FFFF || (uc >= 0xD800 && uc <= 0xDFFF))
    return 0;
  *puc = uc;
  return len;
}

/* Encode uc into out[4]; a surrogate or a value above U+10FFFF gives 0. */
static size_t utf8_encode(hts_UCS4 uc, unsigned char *out) {
  if (uc < 0x80) {
    out[0] = (unsigned char) uc;
    return 1;
  } else if (uc < 0x800) {
    out[0] = (unsigned char) (0xc0 | (uc >> 6));
    out[1] = (unsigned char) (0x80 | (uc & 0x3f));
    return 2;
  } else if (uc < 0x10000) {
    if (uc >= 0xD800 && uc <= 0xDFFF)
      return 0;
    out[0] = (unsigned char) (0xe0 | (uc >> 12));
    out[1] = (unsigned char) (0x80 | ((uc >> 6) & 0x3f));
    out[2] = (unsigned char) (0x80 | (uc & 0x3f));
    return 3;
  } else if (uc <= 0x10FFFF) {
    out[0] = (unsigned char) (0xf0 | (uc >> 18));
    out[1] = (unsigned char) (0x80 | ((uc >> 12) & 0x3f));
    out[2] = (unsigned char) (0x80 | ((uc >> 6) & 0x3f));
    out[3] = (unsigned char) (0x80 | (uc & 0x3f));
    return 4;
  }
  return 0;
}

/* IDNA helpers, over a TypedArray dest. Running out of memory aborts. */
#undef ADD_BYTE
#undef GROWN
#define GROWN(OK)                                                              \
  do {                                                                         \
    if (!(OK))                                                                 \
      abortLog("charset output cannot grow");                                  \
  } while (0)
#define ADD_BYTE(D, C) GROWN(TypedArrayPush(D, (C)))

/* A DNS label holds 63 bytes, "xn--" included, and punycode needs a byte or
   more per code point. */
#define IDNA_LABEL_MAX (63 - 4)

char *hts_convertStringUTF8ToIDNA(hts_span s) {
  TypedArray(char) dest = EMPTY_TYPED_ARRAY;
  size_t i, startSeg;
  int nonAsciiFound;

  for (i = startSeg = 0, nonAsciiFound = 0; i <= s.len; i++) {
    const unsigned char c = i < s.len ? (unsigned char) s.p[i] : 0;
    /* separator (ending, url segment, scheme, path segment, query string) */
    if (c == 0 || c == '.' || c == ':' || c == '/' || c == '?') {
      /* non-empty segment */
      if (startSeg != i) {
        /* IDNA ? */
        if (nonAsciiFound) {
          const size_t segSize = i - startSeg;
          hts_span seg = hts_span_at(&s.p[startSeg], segSize);
          punycode_uint *segInt = NULL;
          size_t segOutputSize;

          punycode_uint output_length;
          punycode_status status;

          /* IDNA prefix */
          ADD_BYTE(dest, 'x');
          ADD_BYTE(dest, 'n');
          ADD_BYTE(dest, '-');
          ADD_BYTE(dest, '-');

          /* copy utf-8 to integers. note: buffer is sufficient! */
          segInt = (punycode_uint *) calloct(segSize, sizeof(punycode_uint));
          if (segInt == NULL) {
            TypedArrayFree(dest);
            return NULL;
          }
          for (segOutputSize = 0; seg.len != 0;) {
            hts_UCS4 uc;
            const size_t utfSeq = utf8_decode(seg, &uc);

            if (utfSeq == 0 || segOutputSize == IDNA_LABEL_MAX) {
              freet(segInt);
              TypedArrayFree(dest);
              return NULL;
            }
            segInt[segOutputSize++] = uc;
            seg = hts_span_skip(seg, utfSeq);
          }

          /* encode */
          output_length = (punycode_uint) TypedArrayRoom(dest);
          while ((status = punycode_encode(
                      (punycode_uint) segOutputSize, segInt, &output_length,
                      &TypedArrayTail(dest))) == punycode_big_output) {
            /* asking past the room doubles the store */
            GROWN(TypedArrayReserve(dest, TypedArrayRoom(dest) + 1));
            output_length = (punycode_uint) TypedArrayRoom(dest);
          }

          /* cleanup */
          freet(segInt);

          /* success ? */
          if (status == punycode_success) {
            TypedArraySize(dest) += output_length;
          } else {
            TypedArrayFree(dest);
            return NULL;
          }
        }
        /* copy ascii segment otherwise */
        else {
          size_t j;
          for(j = startSeg ; j < i ; j++) {
            const char c = s.p[j];
            ADD_BYTE(dest, c);
          }
        }
      }

      /* next segment start */
      startSeg = i + 1;
      nonAsciiFound = 0;

      /* add separator (including terminating \0) */
      ADD_BYTE(dest, c);
    }
    /* found non-ascii */
    else if (c >= 0x80) {
      nonAsciiFound = 1;
    }
  }

  return TypedArrayElts(dest);
}

hts_boolean hts_host_to_ascii(hts_buf dst, hts_span host) {
  char *idna = NULL;
  hts_span src = host;
  hts_boolean fits;

  if (!hts_isStringAscii(host)) {
    idna = hts_convertStringUTF8ToIDNA(host);
    if (idna == NULL)
      return HTS_FALSE;
    src = hts_span_of(idna);
  }
  fits = src.len < dst.size;
  if (fits) {
    // dst may be host itself
    memmove(dst.p, src.p, src.len);
    dst.p[src.len] = '\0';
  }
  freet(idna);
  return fits;
}

hts_boolean hts_isStringIDNA(hts_span s) {
  size_t i, startSeg;
  for (i = startSeg = 0; i <= s.len; i++) {
    const unsigned char c = i < s.len ? s.p[i] : 0;
    if (c == 0 || c == '.' || c == ':' || c == '/' || c == '?') {
      const size_t segSize = i - startSeg;
      /* IDNA segment ? */
      if (segSize > 4 && hts_strncasecmp(&s.p[startSeg], "xn--", 4) == 0) {
        return HTS_TRUE;
      }
      /* next segment start */
      startSeg = i + 1;
    }
  }
  return HTS_FALSE;
}

char *hts_convertStringIDNAToUTF8(hts_span s) {
  TypedArray(char) dest = EMPTY_TYPED_ARRAY;
  size_t i, startSeg;
  for (i = startSeg = 0; i <= s.len; i++) {
    const unsigned char c = i < s.len ? s.p[i] : 0;
    if (c == 0 || c == '.' || c == ':' || c == '/' || c == '?') {
      const size_t segSize = i - startSeg;
      /* IDNA segment ? */
      if (segSize > 4 && hts_strncasecmp(&s.p[startSeg], "xn--", 4) == 0) {
        punycode_status status;
        punycode_uint output_length;
        TypedArray(punycode_uint) output = EMPTY_TYPED_ARRAY;

        /* a 1 GB label would wrap the 32-bit lengths */
        if (segSize > ((punycode_uint) -1) / 4) {
          TypedArrayFree(dest);
          return NULL;
        }
        /* decode, into room for one code point per input byte */
        if (!TypedArrayReserve(output, segSize)) {
          TypedArrayFree(dest);
          return NULL;
        }
        for (output_length = (punycode_uint) TypedArrayCapa(output);
             (status = punycode_decode((punycode_uint) segSize - 4,
                                       &s.p[startSeg + 4], &output_length,
                                       TypedArrayElts(output))) ==
             punycode_big_output;) {
          GROWN(TypedArrayReserve(output, TypedArrayRoom(output) + 1));
          output_length = (punycode_uint) TypedArrayCapa(output);
        }

        /* success ? */
        if (status == punycode_success) {
          punycode_uint j;
          for (j = 0; j < output_length; j++) {
            unsigned char seq[4];
            const size_t n = utf8_encode(TypedArrayNth(output, j), seq);
            size_t k;

            if (n == 0) {
              status = punycode_bad_input;
              break;
            }
            for (k = 0; k < n; k++) {
              ADD_BYTE(dest, (char) seq[k]);
            }
          }
        }

        /* cleanup */
        TypedArrayFree(output);

        /* error ? */
        if (status != punycode_success) {
          TypedArrayFree(dest);
          return NULL;
        }
      } else {
        size_t j;
        for(j = startSeg ; j < i ; j++) {
          const char c = s.p[j];
          ADD_BYTE(dest, c);
        }
      }
      /* next segment start */
      startSeg = i + 1;
      /* add separator (including terminating \0) */
      ADD_BYTE(dest, c);
    }
  }

  return TypedArrayElts(dest);
}

hts_UCS4 *hts_convertUTF8StringToUCS4(hts_span s, size_t *nChars) {
  TypedArray(hts_UCS4) dest = EMPTY_TYPED_ARRAY;

  if (nChars != NULL) {
    *nChars = 0;
  }
  while (s.len != 0) {
    hts_UCS4 uc;
    size_t n = utf8_decode(s, &uc);

    /* each byte of a malformed sequence becomes one U+FFFD */
    if (n == 0) {
      uc = 0xfffd;
      n = 1;
    }
    s = hts_span_skip(s, n);

    /* Emit char */
    ADD_BYTE(dest, uc);
    if (nChars != NULL) {
      (*nChars)++;
    }
  }
  ADD_BYTE(dest, '\0');

  return TypedArrayElts(dest);
}

hts_boolean hts_isStringUTF8(hts_span s) {
  hts_UCS4 uc;

  while (s.len != 0) {
    const size_t n = utf8_decode(s, &uc);

    if (n == 0) {
      return HTS_FALSE;
    }
    s = hts_span_skip(s, n);
  }

  return HTS_TRUE;
}

char *hts_convertUCS4StringToUTF8(const hts_UCS4 *s, size_t nChars) {
  size_t i;
  TypedArray(char) dest = EMPTY_TYPED_ARRAY;
  for(i = 0 ; i < nChars ; i++) {
    unsigned char seq[4];
    size_t n = utf8_encode(s[i], seq), k;

    if (n == 0) {
      n = utf8_encode(0xfffd, seq);
    }
    for (k = 0; k < n; k++) {
      ADD_BYTE(dest, (char) seq[k]);
    }
  }
  ADD_BYTE(dest, '\0');

  return TypedArrayElts(dest);
}

size_t hts_writeUTF8(hts_UCS4 uc, hts_buf dest) {
  unsigned char seq[4];
  const size_t n = utf8_encode(uc, seq);

  /* keep room for a NUL the caller may add */
  if (n == 0 || n >= dest.size) {
    return 0;
  }
  memcpy(dest.p, seq, n);
  return n;
}

size_t hts_readUTF8(hts_span src, hts_UCS4 *puc) {
  hts_UCS4 uc;
  const size_t n = utf8_decode(src, &uc);

  if (n != 0 && puc != NULL) {
    *puc = uc;
  }
  return n;
}

size_t hts_getUTF8SequenceLength(const char lead) {
  return utf8_lead_length((unsigned char) lead);
}

/* Return how a case-folding file system reads uc in ASCII, "" if it drops uc,
   or NULL. */
static const char *fsfold_ascii(hts_UCS4 uc) {
  static const char *const ligatures[] = {"ff",  "fi", "fl", "ffi",
                                          "ffl", "st", "st"};

  switch (uc) {
  case 0xDF: /* sharp s, small and capital */
  case 0x1E9E:
    return "ss";
  case 0x130: /* I with dot above, dotless i */
  case 0x131:
    return "i";
  case 0x17F: /* long s */
    return "s";
  case 0x212A: /* Kelvin sign */
    return "k";
  case 0x37E: /* Greek question mark */
    return ";";
  case 0x1FEF: /* Greek varia */
    return "`";
  }
  if (uc >= 0xFB00 && uc <= 0xFB06)
    return ligatures[uc - 0xFB00];
  if (uc == 0xAD || uc == 0x34F || uc == 0x61C || uc == 0x115F ||
      uc == 0x1160 || uc == 0x17B4 || uc == 0x17B5 ||
      (uc >= 0x180B && uc <= 0x180F) || (uc >= 0x200B && uc <= 0x200F) ||
      (uc >= 0x202A && uc <= 0x202E) || (uc >= 0x2060 && uc <= 0x206F) ||
      uc == 0x3164 || (uc >= 0xFE00 && uc <= 0xFE0F) || uc == 0xFEFF ||
      uc == 0xFFA0 || (uc >= 0xFFF0 && uc <= 0xFFF8) ||
      (uc >= 0x1BCA0 && uc <= 0x1BCA3) || (uc >= 0x1D173 && uc <= 0x1D17A) ||
      (uc >= 0xE0000 && uc <= 0xE0FFF))
    return "";
  return NULL;
}

/* Return a Latin-1 letter decomposed and lowercased (NFD), or NULL. */
static const char *fsfold_latin1(hts_UCS4 uc) {
  /* U+00C0..U+00FF; grave, acute, circumflex, tilde, diaeresis, ring and
     cedilla are U+0300, 0301, 0302, 0303, 0308, 030A and 0327 */
  static const char *const nfd[64] = {
      "a\xcc\x80", "a\xcc\x81", "a\xcc\x82", "a\xcc\x83", "a\xcc\x88",
      "a\xcc\x8a", "\xc3\xa6",  "c\xcc\xa7", "e\xcc\x80", "e\xcc\x81",
      "e\xcc\x82", "e\xcc\x88", "i\xcc\x80", "i\xcc\x81", "i\xcc\x82",
      "i\xcc\x88", "\xc3\xb0",  "n\xcc\x83", "o\xcc\x80", "o\xcc\x81",
      "o\xcc\x82", "o\xcc\x83", "o\xcc\x88", NULL,        "\xc3\xb8",
      "u\xcc\x80", "u\xcc\x81", "u\xcc\x82", "u\xcc\x88", "y\xcc\x81",
      "\xc3\xbe",  NULL,        "a\xcc\x80", "a\xcc\x81", "a\xcc\x82",
      "a\xcc\x83", "a\xcc\x88", "a\xcc\x8a", NULL,        "c\xcc\xa7",
      "e\xcc\x80", "e\xcc\x81", "e\xcc\x82", "e\xcc\x88", "i\xcc\x80",
      "i\xcc\x81", "i\xcc\x82", "i\xcc\x88", NULL,        "n\xcc\x83",
      "o\xcc\x80", "o\xcc\x81", "o\xcc\x82", "o\xcc\x83", "o\xcc\x88",
      NULL,        NULL,        "u\xcc\x80", "u\xcc\x81", "u\xcc\x82",
      "u\xcc\x88", "y\xcc\x81", NULL,        "y\xcc\x88"};

  return uc >= 0xC0 && uc <= 0xFF ? nfd[uc - 0xC0] : NULL;
}

hts_span hts_fsfold_next(hts_span *rest) {
  hts_UCS4 uc = 0;
  const char *fold = NULL;
  size_t n = utf8_decode(*rest, &uc);
  hts_span own;

  if (n != 0) {
    fold = fsfold_ascii(uc);
    if (fold == NULL)
      fold = fsfold_latin1(uc);
  } else {
    n = 1;
  }
  own = hts_span_at(rest->p, n);
  *rest = hts_span_skip(*rest, n);
  return fold != NULL ? hts_span_of(fold) : own;
}

size_t hts_fsfold_prefix(hts_span s, hts_span name) {
  hts_span rest = s;
  size_t i = 0;

  while (i < name.len && !hts_span_empty(rest)) {
    const hts_span as = hts_fsfold_next(&rest);

    if (!hts_span_starts_with_ci(hts_span_skip(name, i), as))
      return 0;
    i += as.len;
  }
  return i == name.len ? s.len - rest.len : 0;
}

void hts_json_string(String *out, const char *s) {
  const unsigned char *p = (const unsigned char *) s;

  StringAddchar(*out, '"');
  while (*p != '\0') {
    const unsigned char c = *p;

    if (c == '"' || c == '\\') {
      StringAddchar(*out, '\\');
      StringAddchar(*out, (char) c);
      p++;
    } else if (c < 0x20 || c == 0x7f) {
      char esc[8];

      snprintf(esc, sizeof(esc), "\\u%04x", (unsigned) c);
      StringCat(*out, esc);
      p++;
    } else if (c < 0x80) {
      StringAddchar(*out, (char) c);
      p++;
    } else {
      /* Emit a sequence verbatim only if it is well-formed UTF-8. */
      hts_UCS4 uc;
      const size_t len = utf8_decode(
          hts_span_at((const char *) p, strnlen((const char *) p, 4)), &uc);

      if (len != 0) {
        StringMemcat(*out, (const char *) p, len);
        p += len;
      } else {
        StringCat(*out, "\\ufffd");
        p++;
      }
    }
  }
  StringAddchar(*out, '"');
}

static void json_key(String *out, const char *name) {
  StringAddchar(*out, ',');
  hts_json_string(out, name);
  StringAddchar(*out, ':');
}

void hts_json_field_string(String *out, const char *name, const char *value) {
  if (value == NULL || value[0] == '\0')
    return;
  json_key(out, name);
  hts_json_string(out, value);
}

void hts_json_field_number(String *out, const char *name, LLint value) {
  json_key(out, name);
  StringCatPrintf(*out, LLintP, value);
}

#undef ADD_BYTE
#undef GROWN
