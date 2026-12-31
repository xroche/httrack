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
/* File: file, URL and socket helpers that htsserver,          */
/*       proxytrack and libhttrack each compile in, unexported  */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTSSHARED_DEFH
#define HTSSHARED_DEFH

#include "htsglobal.h"
#include "htsbasenet.h"
#include "htsnet.h"
#include "htsbuf.h"

#include <stdio.h>
#include <time.h>

/* Not HTSEXT_API, because that breaks the MSVC proxytrack build. */

/* Read one line of fp into s (2 bytes or more, NUL included) and return its
   length, without the bytes hts_shared_linput_drops() names. A line cut at the
   bound has its newline consumed, so the next read is not "", and with
   HTS_LINPUT_DROP_TAIL the rest of the line is skipped. */
int hts_shared_linput(FILE *fp, hts_buf s, int flags);

/* hts_shared_linput() flags. */
#define HTS_LINPUT_SKIP_NUL 1
#define HTS_LINPUT_DROP_TAIL 2

/* Does hts_shared_linput() with these flags drop byte c from a line? CR, TAB
   and form feed always are, and NUL with HTS_LINPUT_SKIP_NUL. */
HTS_CHECK_RESULT hts_boolean hts_shared_linput_drops(char c, int flags);

/* Is s an existing regular file? A plain stat(), with no path conversion. */
hts_boolean hts_shared_fexist(const char *s);

/* Does the link carry an authority ("//host"), after an optional scheme? */
HTS_CHECK_RESULT hts_boolean hts_shared_link_has_authority(const char *lien);

/* Write adr then fil into out as an absolute URL: "http://" first unless adr
   has an authority, and "/" between them unless fil is empty or starts with
   one. Clipped to fit, and FALSE when it did not. */
HTS_CHECK_RESULT hts_boolean hts_url_absolute(hts_buf out, const char *adr,
                                              const char *fil);

/* Wait until soc is readable or deadline passes; a deadline of 0 never
   passes. */
HTS_CHECK_RESULT hts_boolean hts_shared_readable(T_SOC soc, time_t deadline);

/* Read one line off soc into s (1 byte or more, NUL included) and return its
   length, or -1 when its newline did not come before deadline (0: none), the
   peer closed or the read failed. CR, TAB and form feed are dropped. A line
   longer than s is drained to its newline and sets *cut, so its tail is never
   read as a line of its own. */
HTS_CHECK_RESULT int hts_shared_linputsoc(T_SOC soc, hts_buf s, time_t deadline,
                                          hts_boolean *cut);

/* Store the first address of hostname in *server. Return HTS_FALSE when
   hostname is NULL, empty or does not resolve. */
HTS_CHECK_RESULT hts_boolean hts_shared_gethost(const char *hostname,
                                                SOCaddr *server);

/* Open a socktype socket bound to *addr, and listen with backlog unless it is
   SOCK_DGRAM. bound, when not NULL, gets getsockname() before listen(). On
   failure return INVALID_SOCKET, with the socket error in *lasterr when
   lasterr is not NULL. */
T_SOC hts_shared_listen(SOCaddr *addr, int socktype, int backlog,
                        SOCaddr *bound, int *lasterr);

/* Write raw as NUL-terminated lowercase hex. HTS_FALSE, with out emptied, when
   out is shorter than 2 * raw.len + 1. */
HTS_CHECK_RESULT hts_boolean hts_hex_encode(hts_span raw, hts_buf out);

#endif
