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
/*       hash table system (fast index)                         */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTSHASH_DEFH
#define HTSHASH_DEFH

/* Library internal definictions */
#ifdef HTS_INTERNAL_BYTECODE

#include "htsbuf.h"
#include "htsurlport.h"
#include "coucal/coucal.h"

/* Forward definitions */
#ifndef HTS_DEF_FWSTRUCT_hash_struct
#define HTS_DEF_FWSTRUCT_hash_struct
typedef struct hash_struct hash_struct;
#endif

/** Type of hash. **/
typedef enum hash_struct_type {
  HASH_STRUCT_FILENAME = 0,
  HASH_STRUCT_ADR_PATH,
  HASH_STRUCT_ORIGINAL_ADR_PATH,
  HASH_STRUCT_PROBE /* address and path of a -t probe */
} hash_struct_type;

// tables de hachage
void hash_init(httrackp *opt, hash_struct *hash, hts_boolean normalized);
void hash_free(hash_struct *hash);
/* Test helper: HTS_TRUE if the two URLs dedupe together under opt's flags. */
hts_boolean hash_url_equals(httrackp *opt, const char *adra, const char *fila,
                            const char *adrb, const char *filb);
/* Test helper: as hash_url_equals, under HASH's flags and rules. */
hts_boolean hash_url_equals_in(hash_struct *hash, const char *adra,
                               const char *fila, const char *adrb,
                               const char *filb);
/* Build the dedup key of ADR/FIL, the canonical host then the path, into DST,
   with an https host marked under --check-cert. Return it. Each half is
   clipped to fit, so DST is always NUL-terminated.
   It only feeds the hash, which also folds the host's case. */
const char *hash_url_key(hash_struct *hash, const char *adr, const char *fil,
                         hts_buf dst);
/* Return the hashes the link table files ADR/FIL under. Two spellings of one
   URL get the same hash. DST is scratch for the key. */
coucal_hashkeys hash_url_hashes(hash_struct *hash, const char *adr,
                                const char *fil, hts_buf dst);
HTS_CHECK_RESULT int hash_read(const hash_struct *hash, const char *nom1,
                               const char *nom2, hash_struct_type type);
/* Does a link of this run save under SAVE? False with no link table. */
hts_boolean hts_savename_claimed(const httrackp *opt, const char *save);
void hash_write(hash_struct * hash, size_t lpos);
/* Index link lpos as a -t probe only, which the other lookups never see. */
void hash_write_probe(hash_struct *hash, size_t lpos);
/* Return the suffix the collision walk from taken save-name NAME reached,
   every name between being taken, or 0 if unknown. KIND is the naming mode. */
int hash_savename_next(hash_struct *hash, char kind, const char *name);
/* Record that the collision walk from NAME reached suffix N. */
void hash_savename_next_set(hash_struct *hash, char kind, const char *name,
                            int n);
/* Returns the failed script guess whose guessed or final URL is ADR/FIL, or
   NULL. The pointer dies at the next add. */
HTS_CHECK_RESULT const struct hts_guess_miss *
hash_guess_miss(hash_struct *hash, const char *adr, const char *fil);
/* Record MISS under its guessed and its final URL, and hold its save name. */
void hash_guess_miss_add(hash_struct *hash, const struct hts_guess_miss *miss);
/* Is SAVE recorded, or held by a failed script guess? */
HTS_CHECK_RESULT hts_boolean hash_savename_taken(const hash_struct *hash,
                                                 const char *save);
/* hash_savename_fold() starts from this value. */
#define HASH_SAVENAME_SEED ((uint64_t) 14695981039346656037u)
/* Fold S into H as a case-folding file system reads it, so one pass over a
   name hashes each prefix. S ends between code points, as before a '/'. */
uint64_t hash_savename_fold(uint64_t h, hts_span s);
/* May a name recorded by hash_write() or hash_guess_miss_add() fold to H? A
   false answer is certain, a true one needs hash_savename_taken(). */
HTS_CHECK_RESULT hts_boolean hash_savename_may_exist(const hash_struct *hash,
                                                     uint64_t h);
/* Is SAVE, case folded, a folder of a name recorded by hash_write() or
   hash_guess_miss_add()? A rare hash collision answers true wrongly. */
HTS_CHECK_RESULT hts_boolean hash_savename_is_folder(const hash_struct *hash,
                                                     const char *save);
/* Is SAVE held by a failed script guess? */
HTS_CHECK_RESULT hts_boolean hash_savename_held_by_miss(const hash_struct *hash,
                                                        const char *save);
#endif

#endif
