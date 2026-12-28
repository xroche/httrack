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
/* Engine-private state behind httrackp.engine                  */
/* ------------------------------------------------------------ */

#ifndef HTSENGINE_DEFH
#define HTSENGINE_DEFH

#include "htsopt.h"

/** What this mirror holds that a browser refuses from disk (file://). */
typedef struct hts_needs_server {
  int module_scripts; /**< <script type="module"> tags */
  int fetch_calls;    /**< quoted fetch() arguments in script code */
  int root_links;     /**< root-relative links a shared script keeps */
} hts_needs_server;

/** Engine state of one option set. A new member needs no ABI change. */
typedef struct hts_engine {
  hts_boolean in_htsparse;       /**< Is htsparse() inside a page? */
  hts_needs_server needs_server; /**< this mirror's, reset when it starts */
} hts_engine;

/** Return the engine state of OPT, which hts_create_opt() allocated. */
static inline HTS_UNUSED hts_engine *hts_engine_of(const httrackp *opt) {
  return (hts_engine *) opt->engine;
}

#endif
