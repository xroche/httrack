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

/* What a policy grants below one path. WRITE and EXEC include READ, so test
   them with ==. Granting a path twice adds up. */
typedef enum hts_sandbox_access {
  HTS_SANDBOX_READ = 1,                     /* read files, list folders */
  HTS_SANDBOX_WRITE = HTS_SANDBOX_READ | 2, /* also create, write, remove */
  HTS_SANDBOX_EXEC = HTS_SANDBOX_READ | 4   /* also run programs */
} hts_sandbox_access;

typedef struct hts_sandbox_rule {
  char *path;          /* owned */
  unsigned int access; /* hts_sandbox_access bits */
} hts_sandbox_rule;

/* Writes outside the rules are denied once the policy is applied, and so are
   reads and programs when the policy confines them too. */
typedef struct hts_sandbox_policy {
  TypedArray(hts_sandbox_rule) rules;
  hts_boolean confine_reads; /* deny reads outside the rules? */
  hts_boolean confine_exec;  /* deny programs outside EXEC rules? */
  /* Also forbid the system calls a crawl does not need? On OpenBSD such a
     call then kills the process rather than failing. */
  hts_boolean restrict_syscalls;
} hts_sandbox_policy;

typedef enum hts_sandbox_result {
  HTS_SANDBOX_APPLIED,     /* the process is confined */
  HTS_SANDBOX_UNSUPPORTED, /* nothing changed */
  HTS_SANDBOX_FAILED       /* setup failed, maybe halfway: do not go on */
} hts_sandbox_result;

/* Empties p. It then confines only writes, and grants no path. */
void hts_sandbox_init(hts_sandbox_policy *p);

/* Releases what p holds. The applied sandbox does not depend on p. */
void hts_sandbox_free(hts_sandbox_policy *p);

/* Grants access below path, which is skipped at apply time when missing.
   Returns HTS_FALSE when path is empty, when memory runs out, or when a
   write grant would cover the root or the home folder. */
HTS_CHECK_RESULT hts_boolean hts_sandbox_allow(hts_sandbox_policy *p,
                                               const char *path,
                                               hts_sandbox_access access);

/* Set confine_reads and confine_exec first. Grants /dev/null and /tmp for
   writing. When p confines reads or programs, also grants the system
   libraries, /etc and the CA store for reading, and the system programs with
   run_programs. Returns HTS_FALSE when memory runs out, or when /tmp is the
   root or holds the home folder. */
HTS_CHECK_RESULT hts_boolean hts_sandbox_allow_system(hts_sandbox_policy *p,
                                                      hts_boolean run_programs);

/* Can hts_sandbox_apply() confine this process? HTS_FALSE leaves why in
   msg. */
HTS_CHECK_RESULT hts_boolean hts_sandbox_supported(hts_buf msg);

/* Confines the whole process to p, permanently. It must run on the main thread
   before any other thread starts. msg receives the mechanism on
   HTS_SANDBOX_APPLIED, and the reason otherwise. A write rule that now covers
   the root or holds the home folder makes it HTS_SANDBOX_UNSUPPORTED. */
HTS_CHECK_RESULT hts_sandbox_result
hts_sandbox_apply(const hts_sandbox_policy *p, hts_buf msg);

/* Names the sandbox this thread applied, e.g. "Landlock ABI 6", or "". */
const char *hts_sandbox_confined_by(void);

#ifndef HTS_DEF_FWSTRUCT_httrackp
#define HTS_DEF_FWSTRUCT_httrackp
typedef struct httrackp httrackp;
#endif

/* Set dst to the folder part of path, ending with '/', with '\\' read as
   '/'. NULL when path names no folder or the folder does not fit. */
HTS_CHECK_RESULT const char *hts_dirname_of(hts_buf dst, const char *path);

/* Called with a folder the crawl writes in, "" for the current folder. links
   says the folders the links right inside it lead to are written too.
   HTS_FALSE stops the walk. */
typedef hts_boolean (*hts_write_folder_fn)(void *arg, const char *folder,
                                           hts_boolean links);

/* Call fn on each folder a crawl with opt writes in, the list the sandbox
   grants WRITE on besides the system folders. HTS_FALSE when fn returns it,
   or when a folder name does not fit. */
HTS_CHECK_RESULT hts_boolean hts_write_folders(const httrackp *opt,
                                               hts_write_folder_fn fn,
                                               void *arg);

#ifndef _WIN32
#include <limits.h>

/* The size hts_path_resolve_planned() writes. GNU Hurd has no PATH_MAX. */
#ifdef PATH_MAX
#define HTS_PATH_MAX PATH_MAX
#else
#define HTS_PATH_MAX 4096
#endif

/* Resolve path into real[HTS_PATH_MAX] as it will be once the crawl creates its
   missing folders: through the links of its longest existing prefix, with "."
   and ".." applied. HTS_FALSE when it cannot. */
HTS_CHECK_RESULT hts_boolean hts_path_resolve_planned(const char *path,
                                                      char *real);

struct stat;

/* Called with a link and the stat of what it leads to, NULL when nothing. */
typedef void (*hts_link_fn)(void *arg, const char *path,
                            const struct stat *target);

/* Call fn on each symbolic link right inside folder, the current folder when
   empty. */
void hts_folder_links(const char *folder, hts_link_fn fn, void *arg);
#endif

#endif
