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
/* File: httrack.c subroutines:                                 */
/*       various tools (filename analyzing ..)                  */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTSTOOLS_DEFH
#define HTSTOOLS_DEFH

/* specific definitions */
#include "htsglobal.h"
#include "httrack-library.h"
#include "htsbuf.h"

/* Forward definitions */
#ifndef HTS_DEF_FWSTRUCT_httrackp
#define HTS_DEF_FWSTRUCT_httrackp
typedef struct httrackp httrackp;
#endif
#ifndef HTS_DEF_FWSTRUCT_lien_adrfil
#define HTS_DEF_FWSTRUCT_lien_adrfil
typedef struct lien_adrfil lien_adrfil;
#endif
#ifndef HTS_DEF_FWSTRUCT_lien_adrfilsave
#define HTS_DEF_FWSTRUCT_lien_adrfilsave
typedef struct lien_adrfilsave lien_adrfilsave;
#endif

/* Library internal definictions */
#ifdef HTS_INTERNAL_BYTECODE

#include "htslib.h"

/* Why ident_url_relatif() failed. */
enum {
  HTS_URL_ERROR = -1,       /* not a URL it can resolve */
  HTS_URL_UNSUPPORTED = -2, /* a protocol this build lacks */
  HTS_URL_TOO_LONG = -3 /* longer than HTS_URLMAXSIZE, as written or resolved */
};

/* Resolve a link found on page origin_adr/origin_fil into adrfil. Returns 0,
   or a negative HTS_URL_* error. A file:// result needs a file:// page. */
HTS_CHECK_RESULT int ident_url_relatif(const char *lien, const char *origin_adr,
                                       const char *origin_fil,
                                       lien_adrfil *const adrfil);
/* Same as ident_url_relatif(), for a link on the start page: a typed file://
   URL resolves even though the start page is not itself a local file. */
HTS_CHECK_RESULT int ident_url_relatif_start(const char *lien,
                                             const char *origin_adr,
                                             const char *origin_fil,
                                             lien_adrfil *const adrfil);
/* Cut the #fragment off a redirect Location, in place (#204). */
void url_drop_fragment(char *const url);
/* Bounded substring search over data that may hold NUL bytes; NULL if absent.
 */
HTS_CHECK_RESULT const char *hts_memstr(hts_span hay, hts_span needle);

/* Write in s the path from curr's folder to link. Return 0, or -1 when it does
   not fit. Folder case is kept, because a/ and A/ can be two folders. */
HTS_CHECK_RESULT int lienrelatif(hts_buf s, const char *link, const char *curr);
/* Same, ignoring case, for the travel rules: a case-insensitive server serves
   /Dir/ and /dir/ as one folder. */
HTS_CHECK_RESULT int lienrelatif_ci(hts_buf s, const char *link,
                                    const char *curr);
HTS_CHECK_RESULT int link_has_authority(const char *lien);
/* Do the addresses a and b name the same host and port, whatever their scheme
   and login? An empty host matches nothing. */
HTS_CHECK_RESULT hts_boolean hts_adr_same_host(const char *a, const char *b);
/* Does a base href with no authority name a host rather than the relative
   reference RFC 3986 5.2 makes it? True only when its first segment holds a
   dot or a colon, so a dotless "sub/" stays relative. */
HTS_CHECK_RESULT hts_boolean link_base_is_hostname(const char *lien);
/* Does a string hold a path of more than one segment? A script string ending
   in a slash is no evidence alone, because "/", "image/" and "$&/" all end
   that way too. A second slash is. */
hts_boolean link_dir_is_multisegment(const char *lien);
/* Does a fragment or a query open right after a directory path? True for
   "/#top" and "img/#x". False for "page.html#x", for "////#x" which has no
   name, and for "//&num;/#x" where an entity hides an earlier marker. Pass
   the source bytes, because unescape_amp forges a '#' out of "&#35;". */
HTS_CHECK_RESULT hts_boolean link_dir_has_fragment_or_query(const char *lien);
int link_has_authorization(const char *lien);
/* Writes adr into out, keeping its login only when to_fil starts with
   from_fil's folder, byte for byte, or when adr is ftp. HTS_FALSE if out is
   short. */
HTS_CHECK_RESULT hts_boolean adr_login_for_path(hts_buf out, const char *adr,
                                                const char *from_fil,
                                                const char *to_fil);
/* Writes adr without its login into out. HTS_FALSE if out is short. */
HTS_CHECK_RESULT hts_boolean adr_drop_login(hts_buf out, const char *adr);
void long_to_83(int mode, hts_buf n83, char *save);
void longfile_to_83(int mode, hts_buf n83, char *save);
/* Byte before adr, or a space where adr[-1] would underflow, because the tag
   guards read a space as a word boundary. */
HTS_INLINE char html_prevc(const char *adr, const char *start);
HTS_INLINE int __rech_tageq(const char *adr, const char *s);
/* Self-test hook: when N > 0, the Nth project row of the next top index fails
   to allocate. Reset to 0 once it fires. */
extern int topindex_failrow;
HTS_INLINE int __rech_tageqbegdigits(const char *adr, const char *s);
HTS_INLINE int rech_tageq_all(const char *adr, const char *s);

int hts_template_format(FILE *const out, const char *format, ...);
int hts_template_format_str(hts_buf buffer, const char *format, ...);

// Index of a footer {field} in the engine's name table (htstools.c), and the
// slot its value occupies in the values[] handed to hts_footer_format().
typedef enum {
  HTS_FOOTER_ADDR = 0,
  HTS_FOOTER_PATH,
  HTS_FOOTER_URL,
  HTS_FOOTER_DATE,
  HTS_FOOTER_LASTMODIFIED,
  HTS_FOOTER_VERSION,
  HTS_FOOTER_MIME,
  HTS_FOOTER_CHARSET,
  HTS_FOOTER_STATUS,
  HTS_FOOTER_SIZE,
  HTS_FOOTER_FIELD_COUNT
} hts_footer_field_id;

// Join the field names as "{addr} {path} ..." into buffer and return it. It
// aborts if they do not fit. Internal on purpose: hts_footer_field_ok() is the
// exported surface, and a predicate cannot list.
const char *hts_footer_field_list(hts_buf buffer);

// Expand a footer template. A "%s" in it selects the legacy positional model,
// consuming addr, path, date and version in that order; otherwise "{name}" is
// substituted from values, indexed by hts_footer_field_id ("{{"/"}}" emit a
// literal brace, an unknown "{...}" is left verbatim). A NULL slot expands
// empty. Values must already be escaped for the target context by the caller.
// Returns <0 on overflow.
HTS_CHECK_RESULT int
hts_footer_format(hts_buf buffer, const char *footer,
                  const char *const values[HTS_FOOTER_FIELD_COUNT]);

/* prevc is the byte before adr, normally from html_prevc. */
static HTS_ALWAYS_INLINE HTS_UNUSED int
rech_tageq_at(const char *adr, char prevc, const char *s) {
  return (prevc == '<' || is_space(prevc)) && streql(*adr, *s)
             ? __rech_tageq(adr, s)
             : 0;
}

static HTS_ALWAYS_INLINE HTS_UNUSED int rech_tageq(const char *adr,
                                                   const char *s) {
  return rech_tageq_at(adr, adr[-1], s);
}

static HTS_ALWAYS_INLINE HTS_UNUSED int rech_tageqbegdigits(const char *adr,
                                                            const char *s) {
  return (adr[-1] == '<' || is_space(adr[-1])) && streql(*adr, *s)
             ? __rech_tageqbegdigits(adr, s)
             : 0;
}

#define HTS_ENDTOKEN_MAX 4096
/* Returns the length of the value at adr and sets *start to its first byte.
   Reads at most HTS_ENDTOKEN_MAX bytes, blanks included. */
HTS_INLINE int rech_endtoken(const char *adr, const char **start);
int verif_backblue(httrackp * opt, const char *base);
/* Is this the first call for external page nb since the mirror started? */
HTS_CHECK_RESULT hts_boolean verif_external(httrackp *opt, int nb);

int istoobig(httrackp *opt, LLint size, LLint maxhtml, LLint maxnhtml,
             const char *type);
/* Move src onto dst, replacing an existing dst; HTS_TRUE on success. Both paths
   are fconv()'d. A failure leaves the old content at dst or under a logged
   sibling name, and a crash between the two renames leaves only the sibling. */
HTS_CHECK_RESULT hts_boolean hts_rename_over(httrackp *opt, const char *src,
                                             const char *dst);

/* Remove an empty directory at path, so a file can take its name; HTS_TRUE
   once removed. A full directory, or a path ending in a separator, stays.
   errno is left as it was when nothing is removed. */
HTS_CHECK_RESULT hts_boolean hts_rmdir_empty(const char *path);

/* Write `data` to `file`, replacing what it held; HTS_TRUE once it is all on
   disk. */
HTS_CHECK_RESULT hts_boolean hts_write_file(const char *file, hts_span data);

/* Write `data` to `tmp`, then move it onto `dst`, so a reader sees the old
   content or the new, never a part. A failure removes `tmp`, keeps `dst` as
   hts_rename_over() does, and leaves errno set for the caller's log. */
HTS_CHECK_RESULT hts_boolean hts_write_over(httrackp *opt, const char *tmp,
                                            const char *dst, hts_span data);

/* Selftest hook: run the aside fallback directly, on a platform whose rename()
   never reaches it. Both paths are fconv()'d. */
hts_boolean hts_rename_over_aside_selftest(httrackp *opt, const char *src,
                                           const char *dst);

/* Does the winprofile.ini at filename (system charset) declare UTF-8? */
hts_boolean hts_profile_declares_utf8(const char *filename);

/* True when stdout is a real terminal. Gate any VT escape or CR overwrite on
   it: a redirected log keeps that noise forever. */
hts_boolean hts_stdout_isterminal(void);

#endif

#endif
