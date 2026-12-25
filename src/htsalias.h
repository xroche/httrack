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
/* File: htsalias.h subroutines:                                */
/*       alias for command-line options and config files        */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTSALIAS_DEFH
#define HTSALIAS_DEFH

#include "htsglobal.h"
#include "htsarena.h"
#include "htsbuf.h"

/* Library internal definictions */
#ifdef HTS_INTERNAL_BYTECODE
/* Longest significant digit run -N and -L read as a number; more overflows
   every int width and falls back to the option's default. */
#define HTS_SAVENAME_PRESET_MAX_DIGITS 9

/* Does the digit run DIGITS convert to an int rather than overflow? Leading
   zeros cost nothing, so 0000000001 is the value 1. */
hts_boolean optalias_digits_fit(hts_span digits);

/* Class of an option row: how its value is written (see hts_optalias). */
typedef enum hts_optclass {
  HTS_OPT_UNKNOWN = 0,
  HTS_OPT_SINGLE,
  HTS_OPT_ONOFF,
  HTS_OPT_LEVEL,
  HTS_OPT_PARAM,
  HTS_OPT_PARAM1,
  HTS_OPT_PARAM0,
  HTS_OPT_PARAMN
} hts_optclass;

/* hts_words_dangerous() reads an option's danger class as one of these. */
typedef enum hts_optdanger {
  HTS_OPTDANGER_UNSET = 0, /* not classified, so taken as dangerous */
  HTS_OPTDANGER_HARMLESS,
  HTS_OPTDANGER_DANGEROUS,
  HTS_OPTDANGER_ADDRESS, /* its value is judged as a start URL or a filter */
  HTS_OPTDANGER_EXPOSES  /* harmless, but a login bundle must not reach it */
} hts_optdanger;

/* One row of hts_optalias. */
typedef struct hts_optrow {
  const char *name;
  const char *opt;
  hts_optclass cls;
  const char *help;
  hts_optdanger danger;
} hts_optrow;

/* The option table, ended by a row whose name is "". */
extern const hts_optrow hts_optalias[];

int optalias_check(int argc, const char *const *argv, int n_arg,
                   int *return_argc, char **return_argv,
                   size_t return_argv_size, hts_buf return_error);
HTS_CHECK_RESULT int optalias_find(const char *token);
/* Returns the row of the long option NAME (no dashes, no value), also past a
   no, wide- or tiny- prefix, or -1. */
HTS_CHECK_RESULT int optalias_find_long(hts_span name);
HTS_CHECK_RESULT const char *optalias_help(const char *token);
HTS_CHECK_RESULT int optreal_find(const char *token);
/* Steps *AT (start at 1) through the short-option cluster TOKEN (-qO1, -%vO)
   as htscoremain.c's cluster loop splits it, copying each option's name (-O,
   -%P for -&P) to NAME, at least 5 bytes. A glued digit comes back as an
   option of its own (-1), which names none. Returns HTS_FALSE past the end. */
HTS_CHECK_RESULT hts_boolean optcluster_next(const char *token, size_t *at,
                                             hts_buf name);
/* Reads the -%c rate at VAL. Returns the bytes it spans: the number, or the
   rest of the word when no usable rate is there, in which case *RATE is -1. */
size_t optrate_read(const char *val, double *rate);
/* Reads the whole --pause MIN[:MAX] at VAL. Returns how many numbers it read,
   or 0 when a number is missing or junk follows. */
HTS_CHECK_RESULT int optpause_read(const char *val, double *pmin, double *pmax);
/* strtod() with a "." decimal point in any locale, rounding as it does up to 15
   digits and 10^22. It reads no hex, inf or nan. end is set as strtod() sets
   it. */
double hts_strtod_c(const char *s, const char **end);
const char *optreal_value(int p);
const char *optalias_value(int p);

/* Table spelling of CLS ("param1"), or "unknown". */
const char *optclass_name(hts_optclass cls);
/* Does CLS take a value (param, param1, param0, paramn)? */
hts_boolean optclass_takes_param(hts_optclass cls);

/* The command line reads these short options, which no hts_optalias row spells
   alone. */
typedef struct hts_optdanger_row {
  const char *name;
  hts_optdanger danger;
} hts_optdanger_row;

extern const hts_optdanger_row hts_optdanger_short_only[];

/* Returns the class of the short name NAME (-O, -%rf) as optcluster_next()
   writes it. The first hts_optalias row spelling it alone decides, else
   hts_optdanger_short_only, else it is HTS_OPTDANGER_UNSET. */
HTS_CHECK_RESULT hts_optdanger optdanger_short(const char *name);
/* Does the short option NAME (-P, -%X or its spelling -&X) route the crawl
   through a proxy or extra headers, which a login bundle must not reach? */
HTS_CHECK_RESULT hts_boolean optexposes_bundle(const char *name);
const char *hts_gethome(void);
void expand_home(String * str);

/* Command line rebuilt from argv, config files and doit.log. The slots and the
   token arena each grow on demand; the arena is what keeps every argv[] slot,
   and every pointer a caller kept into one, valid. */
typedef struct {
  char **argv; /* argc slots used out of capacity allocated */
  /* per slot: a checked parameter, taken as a value even if it starts with
     '-' (#1425). Set by cmdl_mark_param(). */
  hts_boolean *param;
  /* per slot: 1 + the parameter count of an option the parser read, or 0 */
  int *span;
  int argc;
  int capacity;
  hts_arena tokens;
} cmdl_argv;

/* Prepare an empty command line with room for slots entries. HTS_FALSE if the
   slots cannot be allocated. */
HTS_CHECK_RESULT hts_boolean cmdl_init(cmdl_argv *cmd, int slots);

/* Release cmd; the tokens its argv pointed at die with it. */
void cmdl_free(cmdl_argv *cmd);

/* Append token as the last entry. HTS_FALSE if it does not fit and neither the
   slots nor the arena can be grown. */
HTS_CHECK_RESULT hts_boolean cmdl_add(cmdl_argv *cmd, const char *token);

/* Insert token at 0 <= pos <= argc, shifting the entries above it up by one.
   HTS_FALSE if it does not fit and neither the slots nor the arena can be
   grown. */
HTS_CHECK_RESULT hts_boolean cmdl_ins(cmdl_argv *cmd, const char *token,
                                      int pos);

/* Remove slot 0 <= pos < argc, shifting the entries above it down by one. */
void cmdl_del(cmdl_argv *cmd, int pos);

/* Mark slot pos as an option's parameter; see cmdl_argv::param. */
void cmdl_mark_param(cmdl_argv *cmd, int pos);

typedef enum {
  CMDL_FILE_MISSING, /* not found, or unreadable */
  CMDL_FILE_READ,    /* expanded into the command line */
  CMDL_FILE_NOMEM    /* out of memory, leaving the command line half expanded */
} cmdl_file_result;

/* Expand a config file into cmd, inserting after its program name. */
cmdl_file_result optinclude_file(const char *name, cmdl_argv *cmd);
#endif

#endif
