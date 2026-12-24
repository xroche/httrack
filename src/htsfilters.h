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
/*       filters ("regexp")                                     */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTSFILT_DEFH
#define HTSFILT_DEFH

/* Library internal definictions */
#ifdef HTS_INTERNAL_BYTECODE

#include "htsbase.h"

/* Longest pattern or subject strjoker() reads; past it a hostile pattern
   recurses O(len) deep or runs O(n^2*stars). Real filters and URLs fit, so a
   longer rule could only be stored dead (#1270). */
#define STRJOKER_MAXLEN (HTS_URLMAXSIZE * 2)

/* Which filters fa_strjoker() applies: the URL ones, or the +mime: ones. */
typedef enum hts_joker_kind { HTS_JOKER_URL, HTS_JOKER_MIME } hts_joker_kind;

int fa_strjoker(hts_joker_kind type, char **filters, int nfil, const char *nom,
                LLint *size, int *size_flag, int *depth);
/* fa_strjoker() on both URL forms the engine builds (nom1 full, nom2 without
   scheme); the match latest in the list wins, a "don't know" verdict defers.
   Returns the merged verdict; the out-params carry the winner's values. */
int fa_strjoker_dual(hts_joker_kind type, char **filters, int nfil,
                     const char *nom1, const char *nom2, LLint *size,
                     int *size_flag, int *depth);
/* Largest <N or >N size bound in the first nfil filters, in KiB, or -1. */
LLint fa_size_bound_max(char *const *filters, int nfil);
HTS_INLINE const char *strjoker(const char *chaine, const char *joker, LLint * size,
                          int *size_flag);
/* strjoker() without the failure memo (exponential worst case); test-only
   oracle for the memoized matcher. */
const char *strjoker_nomemo(const char *chaine, const char *joker, LLint *size,
                            int *size_flag);
/* strjoker() reporting the work-budget steps and the recursion depth it spent,
   with their caps; test-only, lets a self-test assert both bound a hostile
   pattern (depth bounds the stack: an uncapped one overflows Windows' 1MB). */
const char *strjoker_bounds(const char *chaine, const char *joker,
                            size_t *nsteps_out, size_t *maxsteps_out,
                            size_t *depth_out, size_t *maxdepth_out);
HTS_CHECK_RESULT const char *strjokerfind(const char *chaine,
                                          const char *joker);
#endif

#endif
