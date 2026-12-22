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
/* File: htslines.h                                             */
/*       line readers for config files and an owner-only file   */
/*       opener, shared by the engine and htsserver             */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTSLINES_DEFH
#define HTSLINES_DEFH

#include "htsglobal.h"
#include "htsbuf.h"
#include "htsstrings.h"

#include <stddef.h>
#include <stdio.h>

/* Open UTF-8 path name for writing ("w" or "wb" only); NULL on failure. On
   Unix the file is owner-only: an existing file is replaced by a new one, so
   the open fails when it cannot be removed, and a link is refused unless it
   leads to a device that is not another user's terminal, or to an owner-only
   pipe. Windows truncates in place, keeping the folder's permissions. */
FILE *hts_fopen_private(const char *name, const char *mode);

/* Like hts_fopen_private(), but on Unix fails if name exists, a link
   included. */
FILE *hts_fopen_private_new(const char *name, const char *mode);

/* Create name empty and owner-only, so that a later "wb" open by code that
   cannot use hts_fopen_private() keeps that mode. HTS_FALSE on failure. */
HTS_CHECK_RESULT hts_boolean hts_create_private(const char *name);

#ifndef _WIN32
#include <sys/types.h>

/* hts_fopen_private(), or _new() when excl, treating owner as us. Declared
   for the self-tests. */
HTS_CHECK_RESULT FILE *hts_fopen_private_as(const char *name, const char *mode,
                                            hts_boolean excl, uid_t owner);
#endif

/* Flags for the readers below, which always drop CR. */
#define HTS_LINE_DROP_TAB 1 /* TAB */
#define HTS_LINE_DROP_NUL 2 /* NUL */
#define HTS_LINE_DROP_FF 4  /* form feed */

/* Read a line into s, NUL included, and consume its rest. HTS_TRUE when a
   non-space byte was dropped. At EOF it reads an empty line. */
hts_boolean hts_readline(FILE *fp, hts_buf s, int flags);

/* linput() reads like hts_readline(), with HTS_LINE_DROP_TAB |
   HTS_LINE_DROP_FF, and returns the number of bytes stored. */
int linput(FILE *fp, hts_buf s);

/* hts_readline() trimmed and joined after a trailing backslash. Leading spaces
   and backslashes count against s.size, so "abc\\\n\n" at 4 is cut. */
hts_boolean hts_readline_cpp(FILE *fp, hts_buf s, int flags);

/* The limit for files httrack writes itself. */
#define HTS_READLINE_ALLOC_MAX ((size_t) 1 << 20)

/* hts_readline() into a line growing to limit bytes. HTS_TRUE when the line
   was longer, whitespace included, and then line holds its start. */
hts_boolean hts_readline_alloc(FILE *fp, String *line, size_t limit, int flags);

#endif
