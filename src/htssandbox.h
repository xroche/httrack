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
/* File: htssandbox.h subroutines:                              */
/*       confine the process to the paths a crawl needs         */
/* ------------------------------------------------------------ */

#ifndef HTSSANDBOX_DEFH
#define HTSSANDBOX_DEFH

#include "htsglobal.h"
#include "htsarrays.h"
#include "htsbuf.h"

/* What a policy grants below one path. Granting a path twice adds up. */
typedef enum hts_sandbox_access {
  HTS_SANDBOX_READ = 1,  /* read files and list directories */
  HTS_SANDBOX_WRITE = 3, /* also create, write, rename and remove */
  HTS_SANDBOX_EXEC = 5   /* also run programs */
} hts_sandbox_access;

typedef struct hts_sandbox_rule {
  char *path;          /* owned */
  unsigned int access; /* hts_sandbox_access bits */
} hts_sandbox_rule;

/* Everything outside the rules is denied once the policy is applied. */
typedef struct hts_sandbox_policy {
  TypedArray(hts_sandbox_rule) rules;
} hts_sandbox_policy;

typedef enum hts_sandbox_result {
  HTS_SANDBOX_APPLIED,     /* the process is confined */
  HTS_SANDBOX_UNSUPPORTED, /* no mechanism here: nothing changed */
  HTS_SANDBOX_FAILED       /* setup failed: see the message */
} hts_sandbox_result;

/* Empties p: no path granted. Without an HTS_SANDBOX_EXEC rule, no program
   may run. */
void hts_sandbox_init(hts_sandbox_policy *p);

/* Releases what p holds. p may be applied before it is freed. */
void hts_sandbox_free(hts_sandbox_policy *p);

/* Grants access below path. Returns HTS_FALSE when path is empty or memory
   runs out. A path missing at apply time is skipped. */
HTS_CHECK_RESULT hts_boolean hts_sandbox_allow(hts_sandbox_policy *p,
                                               const char *path,
                                               hts_sandbox_access access);

/* Grants what every confined process needs: the system libraries, /etc and
   the CA store for reading, /dev/null and the temporary directory for
   writing. With run_programs, the system programs may run too. Returns
   HTS_FALSE when memory runs out. */
HTS_CHECK_RESULT hts_boolean hts_sandbox_allow_system(hts_sandbox_policy *p,
                                                      hts_boolean run_programs);

/* Confines the calling thread, and every thread and process it starts later,
   to p. It cannot be undone, and threads already running keep their rights,
   so call it before starting any. On HTS_SANDBOX_FAILED, err holds why. */
HTS_CHECK_RESULT hts_sandbox_result
hts_sandbox_apply(const hts_sandbox_policy *p, hts_buf err);

/* The mechanism hts_sandbox_apply() uses here, such as "landlock", or NULL
   when this build has none. The running kernel may still lack it. */
HTS_CHECK_RESULT const char *hts_sandbox_backend(void);

#endif
