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
/* File: htsparse.h parser                                      */
/*       html/javascript/css parser                             */
/*       and other parser routines                              */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTSPARSE_DEFH
#define HTSPARSE_DEFH

#include "htsglobal.h"
#include "htsurlport.h"
#include "htsbuf.h"

/* Forward definitions */
#ifndef HTS_DEF_FWSTRUCT_htsblk
#define HTS_DEF_FWSTRUCT_htsblk
typedef struct htsblk htsblk;
#endif
#ifndef HTS_DEF_FWSTRUCT_hts_fetch_end
#define HTS_DEF_FWSTRUCT_hts_fetch_end
typedef struct hts_fetch_end hts_fetch_end;
#endif
#ifndef HTS_DEF_FWSTRUCT_robots_wizard
#define HTS_DEF_FWSTRUCT_robots_wizard
typedef struct robots_wizard robots_wizard;
#endif
#ifndef HTS_DEF_FWSTRUCT_hash_struct
#define HTS_DEF_FWSTRUCT_hash_struct
typedef struct hash_struct hash_struct;
#endif

#ifndef HTS_DEF_FWSTRUCT_htsmoduleStructExtended
#define HTS_DEF_FWSTRUCT_htsmoduleStructExtended
typedef struct htsmoduleStructExtended htsmoduleStructExtended;
#endif
/* How a body that the engine wrote itself is saved. */
typedef enum hts_errpage {
  HTS_ERRPAGE_NONE = 0,  /* not an error page */
  HTS_ERRPAGE_ERROR = 1, /* an error page, saved unscanned as a non-HTML file */
  HTS_ERRPAGE_MOVED = 2 /* a --clean-urls moved page, saved unscanned as HTML */
} hts_errpage;

struct htsmoduleStructExtended {
  /* Main object */
  htsblk *r_;

  /* Error handling */
  int *error_;
  volatile int *exit_xh_;
  hts_errpage *store_errpage_;
  hts_boolean *cancelled_; /* did the user cut r's transfer? */
  hts_fetch_end *end_;     /* how r's transfer ended */

  /* Structural */
  int *filptr_;
  char ***filters_;
  robots_wizard *robots_;
  hash_struct *hash_;

  /* Base & codebase */
  char *base;
  char *codebase;

  /* Index */
  int *makeindex_done_;
  FILE **makeindex_fp_;
  int *makeindex_links_;
  char *makeindex_firstlink_;

  /* Html templates */
  char *template_header_;
  char *template_body_;
  char *template_footer_;

  /* Specific to downloads */
  LLint *stat_fragment_;
  TStamp *makestat_time_;
  FILE *makestat_fp;
  LLint *makestat_total_;
  int *makestat_lnk_;
  FILE *maketrack_fp;

  /* Function-dependant */
  char *loc_;
  TStamp *last_info_shell_;
  int *info_shell_;

};

/* Library internal definictions */
#ifdef HTS_INTERNAL_BYTECODE

/*
  Main parser, attempt to scan links inside the html/css/js file
  Parameters: The public module structure, and the private module variables
*/
HTS_CHECK_RESULT int htsparse(htsmoduleStruct *str,
                              htsmoduleStructExtended *stre);

/* Strip the scheme's default port from an absolute link's authority, in
   place. A "//" link takes the scheme of origin_adr, the address it resolves
   against, which may be NULL for http. */
void hts_strip_default_port(hts_buf link, const char *origin_adr);

/* Self-test hook: 's' through escape_url_parens (in place) or html_inline_safe
   into 'out', the latter in its URL mode when 'url' is set. Returns out.p. */
const char *hts_parse_escape_selftest(const hts_boolean parens,
                                      const hts_boolean url,
                                      const char *const s, hts_buf out);

/* This says how hts_script_states_selftest() reads its input. */
typedef struct hts_script_states_mode {
  hts_boolean incss;       /* is it CSS rather than JavaScript? */
  hts_boolean css_file;    /* is it a whole stylesheet? */
  hts_boolean js_literals; /* is it JavaScript, not another script type? */
  hts_boolean entities;    /* does it decode entities, as a handler does? */
} hts_script_states_mode;

/* Self-test hook: run the script automaton over 's'. It writes per byte the
   state it leaves: c code, / division, q string, m comment, r regex, t
   template text. Returns out.p. */
const char *hts_script_states_selftest(const char *const s,
                                       const hts_script_states_mode mode,
                                       hts_buf out);

/* Self-test hook: 'tag' (from its name) with a '|' where each attribute and
   the closing '>' start, as at_tag_attr() sees them. The caller freet()s. */
HTS_OWNED char *hts_parse_attr_walk_selftest(const char *const tag);

/* Most bytes htsparse() buffers for the rewritten copy of a page of
   'page_size' bytes: 256 MiB, or four times a larger page, at most INT_MAX.
   The copy is saved truncated there. */
size_t hts_parse_sink_limit(const LLint page_size);

/* Self-test hook: lowers the 256 MiB floor of hts_parse_sink_limit() to
   'limit' bytes. A value out of (0, 256 MiB] restores it. Not thread-safe. */
void hts_parse_sink_set_min_limit(const LLint limit);

/* Self-test hook: appends 's' 'count' times to a sink capped at 'limit' bytes,
   raw or fully html-escaped, then 'tail' raw unless NULL. Returns the bytes
   kept, and sets *capped when the cap turned a write down. */
size_t hts_parse_sink_limit_selftest(const size_t limit,
                                     const hts_boolean escaped,
                                     const char *const s, const int count,
                                     const char *const tail,
                                     hts_boolean *const capped);

/* Self-test hook: 's' through each parser output writer, joined by '|', for a
   page saved as HTML or not and the given script state. The caller freet()s. */
HTS_OWNED char *hts_parse_sink_selftest(const hts_boolean enabled,
                                        const int inscript,
                                        const int inscript_tag,
                                        const int inscriptgen,
                                        const char *const s);

/* A srcset candidate URL ended at "rest", the rest of the buffer. Return the
   end of its descriptor, and set *next to the next candidate or to NULL when
   the list ends. "quote" is the value's closing quote or NUL, and "unquoted"
   says whitespace or any quote ends the value. */
const char *hts_srcset_skip(hts_span rest, char quote, hts_boolean unquoted,
                            const char **next);

/*
  Does a quoted string the dirty parser found look like a link? "str" is the
  string as the source spells it. "lastc" is the first non-blank byte
  after its closing quote, and "inscript" says it sits in JavaScript or CSS,
  not in a tag attribute. The verdict is taken on what the cut at '#' and '?'
  leaves, so "/#top" is judged as "/". A string of HTS_URLMAXSIZE bytes or more
  is refused, a length the parser never offers.
*/
HTS_CHECK_RESULT hts_boolean hts_dirty_link_is_url(httrackp *opt, hts_span str,
                                                   char lastc,
                                                   hts_boolean inscript);

/* A link the script scanner found, as an offset and a length from the cursor
   it was given. "unquoted_end" is the byte an unquoted CSS url() operand stops
   at, and '\0' when the operand was quoted. "is_module" marks a JavaScript
   module specifier, which resolves against the script rather than the page.
   "escape_parens" marks a CSS url(), whose rewrite keeps ( and ) encoded.
   "entity_quote" is the quote a style attribute wrote as an entity, as in
   url(&quot;a.png&quot;), so the link ends at the matching entity. All fields
   are zero when the scanner found nothing. */
typedef struct hts_js_link {
  int offset;
  int length;
  char unquoted_end;
  hts_boolean is_module;
  hts_boolean escape_parens;
  char entity_quote;
} hts_js_link;

/*
  Is the quoted string opening at "quote" the operand of a dynamic
  import(...)? "buffer" is the document's first byte, where the backward walk
  stops. False when the keyword is the tail of a longer name, a property
  access, or preceded by a quote. The walk reads the bytes before the quote
  and nothing else, so it cannot tell code from a comment. The parser's
  comment automaton is what keeps the dirty scan out of a line or block
  comment, so this is never asked there.
*/
HTS_CHECK_RESULT hts_boolean hts_js_quote_is_import_arg(const char *quote,
                                                        const char *buffer);

/* What the parser does with the value of a known attribute. */
typedef enum hts_attr_kind {
  HTS_ATTR_LINK,    /* src=, background=: a link to capture */
  HTS_ATTR_HOTSPOT, /* hotspot=, hotspot1=: the name may end in digits */
  HTS_ATTR_REFRESH, /* content=: a link only in a META refresh */
  HTS_ATTR_LEAVE,   /* action=: rewrite the link, never capture it */
  HTS_ATTR_EVENT,   /* onClick=: inline script */
  HTS_ATTR_STYLE    /* style=: inline CSS */
} hts_attr_kind;

typedef struct hts_attr {
  const char *name;
  hts_attr_kind kind;
} hts_attr;

/* Attribute names that never hold a link, ending with "". */
extern const char *const hts_nodetect[];

/* Top-level MIME types, ending with "". */
extern const char *const hts_main_mime[];

/* The known attributes, ending with a NULL name. */
extern const hts_attr hts_attrs[];

/*
  Which known attribute is written at "html", followed by '='? The byte before
  "html" must be '<' or a space. The event and style rows are skipped unless
  "scripts". Returns the row and sets *value to the offset just past the '=',
  or returns NULL and sets *value to 0.
*/
HTS_CHECK_RESULT const hts_attr *
hts_attr_match(const char *html, hts_boolean scripts, int *value);

/*
  Does the script or CSS at "cursor" hand a URL to .src, .location, .href,
  .open, .replace, .link, url(), import or a module specifier after "from"?
  "buffer" is the first byte of the document, which the keyword tests read
  backwards from. "in_tag" says the script is an attribute value such as
  onclick="...", and "tag_lastc" the quote that attribute is written with.
  "in_css" lets url() take an unquoted operand. Fills "link" and answers true
  when a URL was found.
*/
HTS_CHECK_RESULT hts_boolean hts_js_scan_link(
    httrackp *opt, const char *cursor, const char *buffer, hts_boolean in_tag,
    char tag_lastc, hts_boolean in_css, hts_js_link *link);

/*
  May the dirty parser take the in-tag quoted value at "quote" for a link?
  "tag_start" is the tag's first byte, the '<'. False when the quote is not an
  attribute value. Also false for the attribute names that never carry one:
  hts_nodetect (id, name and friends) and an xmlns declaration.
*/
hts_boolean hts_dirty_attr_detectable(const char *quote, const char *tag_start);

/*
  Finds the attribute name owning the quoted value at "quote" inside the tag
  starting at "tag_start", spanning [name, *nend). Returns NULL when the quote
  is not an attribute value, and leaves *nend unspecified when it does.
*/
HTS_CHECK_RESULT const char *hts_dirty_attr_name(const char *quote,
                                                 const char *tag_start,
                                                 const char **nend);

/* Does a redirect (cur_adr,cur_fil)->(moved_adr,moved_fil) stay on one saved
   file? Under --clean-urls it compares the name the source holds (cur_sav,
   or its page name when empty or a placeholder) with the target's. Otherwise
   it is hts_redirect_same_savefile(). Crawl thread only. */
HTS_CHECK_RESULT hts_boolean hts_redirect_same_file(
    httrackp *opt, hash_struct *hash, const char *cur_adr, const char *cur_fil,
    const char *cur_sav, const char *moved_adr, const char *moved_fil);

/*
  Non-zero if a redirect (cur_adr,cur_fil)->(moved_adr,moved_fil) saves to the
  same local file, where a "moved" stub would point at itself (#159).
  hash_url_equals folds www and splits http/https, so it cannot replace this.
*/
HTS_CHECK_RESULT hts_boolean hts_redirect_same_savefile(httrackp *opt,
                                                        const char *cur_adr,
                                                        const char *cur_fil,
                                                        const char *moved_adr,
                                                        const char *moved_fil);

/*
  Did a postprocess-html callback's reply come out of the engine's own storage
  (buffer, capa)? Such a reply, maybe offset past a BOM, was edited in place
  and must be moved down rather than appended onto itself.
*/
hts_boolean hts_postprocess_reply_inplace(const char *html, const char *buffer,
                                          size_t capa);

/*
  Can a postprocess-html callback's reply be applied? "html" and "len" are what
  it returned, "buffer", "size" and "capa" what it was handed. An in-place reply
  holds only the bytes the engine gave it, counted from its own offset. A reply
  carrying its own buffer is bounded by that buffer instead. Neither may report
  a negative count, which an int "len" allows.
*/
HTS_CHECK_RESULT hts_boolean hts_postprocess_reply_ok(const char *html, int len,
                                                      const char *buffer,
                                                      size_t size, size_t capa);

/*
  Say once that the -#L link cap is full and record the abort. Callable
  from the parser and the mirror loop.
*/
void maxlinks_give_up(httrackp *opt, volatile int *exit_xh);

#endif

#endif
