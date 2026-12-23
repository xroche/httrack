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
/*       main routine (first called)                            */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTSMAINHSR_DEFH
#define HTSMAINHSR_DEFH

// --assume standard
#define HTS_ASSUME_STANDARD \
  "php2 php3 php4 php cgi asp jsp pl cfm nsf=text/html"

#include "htsglobal.h"
#include "htsopt.h"

/* Library internal definictions */
#ifdef HTS_INTERNAL_BYTECODE

#include "htsbuf.h"

/* Read the digits glued after the option letter at *com (as in -c8) into *out
   if in [min, max], and move *com onto the last digit, refused or not. Unlike
   hts_scan_llint(), it skips no white space and stops on the last digit, not
   past it. On HTS_SCAN_NONE (no digit) neither *com nor *out changes. */
hts_scan_result cmdl_glued_llint(char **com, LLint min, LLint max, LLint *out);
hts_scan_result cmdl_glued_int(char **com, int min, int max, int *out);

/* Rewrite one argv word in place as the command line reads it: CR, LF, TAB,
   FF and VT become spaces, (none) an empty word, and -& the -% prefix. The
   word never grows. */
void cmdl_clean_word(char *word);

/* Absolute path of the running executable, or NULL where the OS will not say
   and argv[0] is the only clue left. Fills dst. */
HTS_CHECK_RESULT const char *hts_self_path(hts_buf dst);

/* Write the data directory holding the HTML templates into dst (clipped,
   trailing '/' included): builtin when it is there, else a layout under
   selfpath's directory. selfpath may be NULL, builtin empty. */
void hts_resolve_datadir(hts_buf dst, const char *selfpath,
                         const char *builtin);

#include "htsstrings.h"

/* Expand a leading ~ of the output path s, turn '\' into '/' and end it with
   '/'. A trailing '#' becomes defaultname, entities decoded, without its
   login or >post: data. defaultname is cut at its first '#' after the login.
   Returns 1 when '#' was expanded. */
int check_path(String *s, char *defaultname);

#endif

#endif
