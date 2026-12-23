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

Please visit our Website: http://www.httrack.com
*/

/* ------------------------------------------------------------ */
/* File: htstag.h subroutines:                                  */
/*       read one tag as a browser does (WHATWG 13.2.5)         */
/* ------------------------------------------------------------ */

/* The reader keeps no state and allocates nothing. Every span it returns
   points into the input. Internal: nothing here is exported or installed. */

#ifndef HTSTAG_DEFH
#define HTSTAG_DEFH

#include "htsglobal.h"
#include "htsurlport.h"

#include <stddef.h>

typedef enum hts_tag_kind {
  HTS_TAG_START,   /* <a ...> */
  HTS_TAG_END,     /* </a ...>: its attributes are never offered */
  HTS_TAG_COMMENT, /* <!-- ... --> or --!> */
  HTS_TAG_DECL     /* <!x, <?x, </3, </>: ends at the first '>' */
} hts_tag_kind;

typedef enum hts_tag_syntax {
  HTS_TAG_HTML /* page bytes */
} hts_tag_syntax;

typedef enum hts_tag_quote {
  HTS_TAG_NO_VALUE, /* <a download> */
  HTS_TAG_BARE,     /* href=x */
  HTS_TAG_DOUBLE,   /* href="x" */
  HTS_TAG_SINGLE    /* href='x' */
} hts_tag_quote;

typedef struct hts_tag {
  hts_tag_kind kind;
  hts_tag_syntax syntax;
  hts_span name; /* raw bytes, empty for a comment or declaration */
  hts_span all;  /* '<' to '>' included, or to the input end */
  /* After the name, up to the closing '>' or "/>". Empty for an end tag.
     In a cut tag it stops before the attribute the cut touches. */
  hts_span attrs;
  hts_boolean self_closing; /* ends with "/>" */
  hts_boolean cut;          /* the input ended inside it */
} hts_tag;

typedef struct hts_tag_attr {
  hts_span name;  /* raw bytes, never empty */
  hts_span value; /* raw bytes without the quotes, entities not decoded */
  hts_tag_quote quote;
} hts_tag_attr;

/* Read the tag whose '<' is in.p[0]. FALSE when that '<' is text. */
HTS_CHECK_RESULT hts_boolean hts_tag_read(hts_span in, hts_tag_syntax syntax,
                                          hts_tag *tag);

/* Read the attribute at the start of *rest and step past it. FALSE at the
   end of the tag. Start with rest = tag->attrs. */
HTS_CHECK_RESULT hts_boolean hts_tag_attr_next(hts_span *rest,
                                               hts_tag_syntax syntax,
                                               hts_tag_attr *attr);

/* Is the tag's name this lower-case word? */
HTS_CHECK_RESULT hts_boolean hts_tag_is(const hts_tag *tag, const char *name);

/* Find the first attribute called name, compared without case. */
HTS_CHECK_RESULT hts_boolean hts_tag_find(const hts_tag *tag, const char *name,
                                          hts_tag_attr *attr);

/* Return the offset in body of the end tag that closes a raw-text or RCDATA
   element called name, or body.len when none is left. A "script" body
   follows the script data states. */
size_t hts_tag_body_end(hts_span body, hts_span name);

#endif
