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
/* File: htswinprofile.h subroutines:                           */
/*       winprofile.ini settings to engine options               */
/* ------------------------------------------------------------ */

#ifndef HTSWINPROFILE_DEFH
#define HTSWINPROFILE_DEFH

#include "httrack-library.h"

/* hts_winprofile_argv_dropped(), also setting used[i] for each row of
   winprofile_keys[] the conversion read, so the self-test can hold the code
   against the table. USED and DROPPED may be NULL. */
HTS_CHECK_RESULT char **hts_winprofile_argv_used(const char *text, size_t len,
                                                 int *argc, hts_boolean *used,
                                                 char ***dropped);

/* Is every option in the N WORDS one hts_winprofile_argv() can send, with a
   value it builds itself? Its last check, exposed to the self-test. */
HTS_CHECK_RESULT hts_boolean hts_winprofile_allowed(const char *const *words,
                                                    size_t n);

/* May W, a start URL or a filter rule, go on the command line? Neither may
   start with -- or -# or hold a raw control byte. A URL may be a local file, a
   login or any scheme, but holds no post file or '@' word, also once decoded.
   A login bundle passes only on a URL a profile's URL box would accept. */
HTS_CHECK_RESULT hts_boolean hts_words_address_ok(const char *w);

/* Is W free of control bytes, which the command line turns into spaces? */
HTS_CHECK_RESULT hts_boolean hts_word_printable(const char *w);

#endif
