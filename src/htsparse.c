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
/* File: htsparse.c parser                                      */
/*       html/javascript/css parser                             */
/*       and other parser routines                              */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include <fcntl.h>
#include <limits.h>

/* File defs */
#include "htscore.h"

/* specific definitions */
#include "htsbase.h"
#include "htsio.h"
#include "htsnet.h"
#include "htsbauth.h"
#include "htsmd5.h"
#include "htsindex.h"
#include "htslines.h"
#include "htscharset.h"
#include "htsencoding.h"
#include "htssniff.h"
#include "htsname.h"
#include "htsthread.h"

/* external modules */
#include "htsmodules.h"

// htswrap_add
#include "htswrap.h"

// parser
#include "htsparse.h"
#include "htstag.h"
#include "htsmirror.h"
#include "htssinglefile.h"
#include "htsback.h"
#include "htsfetch.h"

// arrays
#include "htsarrays.h"
#include "htsevents.h"
#include "htscontrol.h"

/* Room a later stage still needs inside lien[]: a scheme it may prepend
   ("http://") plus a ".class" it may append, and the NUL. */
#define HTS_LINK_TAIL_ROOM 16

/** Append bytes to the output buffer up to the pointer 'html'. **/
#define HT_add_adr                                                             \
  do {                                                                         \
    if (ps->sink.enabled && ps->html != ps->lastsaved) {                       \
      sink_add_n(&ps->sink,                                                    \
                 hts_span_at(served_at(ps->served, r, ps->lastsaved),          \
                             (size_t) (ps->html - ps->lastsaved)));            \
      ps->lastsaved = ps->html;                                                \
    }                                                                          \
  } while (0)

#define _ROBOTS      ((robots_wizard*)opt->robotsptr)

/* States of the script and style automaton. INSCRIPT_DEFAULT is not a state
   but the 0 that marks a table cell with no rule. */
typedef enum {
  INSCRIPT_DEFAULT = 0,
  INSCRIPT_START,
  INSCRIPT_ANTISLASH,
  INSCRIPT_INQUOTE,
  INSCRIPT_INQUOTE2,
  INSCRIPT_SLASH,
  INSCRIPT_SLASHSLASH,
  INSCRIPT_COMMENT,
  INSCRIPT_COMMENT2,
  INSCRIPT_ANTISLASH_IN_QUOTE,
  INSCRIPT_ANTISLASH_IN_QUOTE2,
  INSCRIPT_SLASH_REGEX,
  INSCRIPT_REGEX,
  INSCRIPT_REGEX_CLASS,
  INSCRIPT_ANTISLASH_IN_REGEX,
  INSCRIPT_ANTISLASH_IN_REGEX_CLASS,
  INSCRIPT_TEMPLATE,
  INSCRIPT_ANTISLASH_IN_TEMPLATE,
  INSCRIPT_TEMPLATE_DOLLAR,
  INSCRIPT_NSTATES
} INSCRIPT;

#define INSCRIPT_ANY_CHAR 256 /* column holding the state's default move */

/* A 0 cell takes the row's INSCRIPT_ANY_CHAR move. */
static const unsigned char inscript_table[INSCRIPT_NSTATES][257] = {
    [INSCRIPT_START] = {[INSCRIPT_ANY_CHAR] = INSCRIPT_START,
                        ['\\'] = INSCRIPT_ANTISLASH,
                        ['\''] = INSCRIPT_INQUOTE,
                        ['"'] = INSCRIPT_INQUOTE2,
                        ['`'] = INSCRIPT_TEMPLATE,
                        ['/'] = INSCRIPT_SLASH},
    /* \ escapes the next character whatever it is */
    [INSCRIPT_ANTISLASH] = {[INSCRIPT_ANY_CHAR] = INSCRIPT_START},
    [INSCRIPT_INQUOTE] = {[INSCRIPT_ANY_CHAR] = INSCRIPT_INQUOTE,
                          ['\''] = INSCRIPT_START,
                          ['\\'] = INSCRIPT_ANTISLASH_IN_QUOTE},
    [INSCRIPT_INQUOTE2] = {[INSCRIPT_ANY_CHAR] = INSCRIPT_INQUOTE2,
                           ['"'] = INSCRIPT_START,
                           ['\\'] = INSCRIPT_ANTISLASH_IN_QUOTE2},
    [INSCRIPT_SLASH] = {[INSCRIPT_ANY_CHAR] = INSCRIPT_START,
                        ['/'] = INSCRIPT_SLASHSLASH,
                        ['*'] = INSCRIPT_COMMENT},
    /* LF ends a // comment, and in JavaScript CR, U+2028 and U+2029 too */
    [INSCRIPT_SLASHSLASH] =
        {[INSCRIPT_ANY_CHAR] = INSCRIPT_SLASHSLASH, ['\n'] = INSCRIPT_START},
    [INSCRIPT_COMMENT] =
        {[INSCRIPT_ANY_CHAR] = INSCRIPT_COMMENT, ['*'] = INSCRIPT_COMMENT2},
    /* saw * inside a block comment */
    [INSCRIPT_COMMENT2] = {[INSCRIPT_ANY_CHAR] = INSCRIPT_COMMENT,
                           ['/'] = INSCRIPT_START,
                           ['*'] = INSCRIPT_COMMENT2},
    [INSCRIPT_ANTISLASH_IN_QUOTE] = {[INSCRIPT_ANY_CHAR] = INSCRIPT_INQUOTE},
    [INSCRIPT_ANTISLASH_IN_QUOTE2] = {[INSCRIPT_ANY_CHAR] = INSCRIPT_INQUOTE2},
    /* this '/' starts a regex, unless the next byte opens a comment */
    [INSCRIPT_SLASH_REGEX] = {[INSCRIPT_ANY_CHAR] = INSCRIPT_REGEX,
                              ['/'] = INSCRIPT_SLASHSLASH,
                              ['*'] = INSCRIPT_COMMENT,
                              ['['] = INSCRIPT_REGEX_CLASS,
                              ['\\'] = INSCRIPT_ANTISLASH_IN_REGEX},
    [INSCRIPT_REGEX] = {[INSCRIPT_ANY_CHAR] = INSCRIPT_REGEX,
                        ['/'] = INSCRIPT_START,
                        ['['] = INSCRIPT_REGEX_CLASS,
                        ['\\'] = INSCRIPT_ANTISLASH_IN_REGEX},
    /* in [...], a '/' does not end the regex */
    [INSCRIPT_REGEX_CLASS] = {[INSCRIPT_ANY_CHAR] = INSCRIPT_REGEX_CLASS,
                              [']'] = INSCRIPT_REGEX,
                              ['\\'] = INSCRIPT_ANTISLASH_IN_REGEX_CLASS},
    [INSCRIPT_ANTISLASH_IN_REGEX] = {[INSCRIPT_ANY_CHAR] = INSCRIPT_REGEX},
    [INSCRIPT_ANTISLASH_IN_REGEX_CLASS] = {[INSCRIPT_ANY_CHAR] =
                                               INSCRIPT_REGEX_CLASS},
    /* in the text of a `...` literal, quotes are plain bytes */
    [INSCRIPT_TEMPLATE] = {[INSCRIPT_ANY_CHAR] = INSCRIPT_TEMPLATE,
                           ['`'] = INSCRIPT_START,
                           ['\\'] = INSCRIPT_ANTISLASH_IN_TEMPLATE,
                           ['$'] = INSCRIPT_TEMPLATE_DOLLAR},
    [INSCRIPT_ANTISLASH_IN_TEMPLATE] = {[INSCRIPT_ANY_CHAR] =
                                            INSCRIPT_TEMPLATE},
    /* a '{' after '$' opens a ${...}, whose inside is code */
    [INSCRIPT_TEMPLATE_DOLLAR] = {[INSCRIPT_ANY_CHAR] = INSCRIPT_TEMPLATE,
                                  ['`'] = INSCRIPT_START,
                                  ['\\'] = INSCRIPT_ANTISLASH_IN_TEMPLATE,
                                  ['$'] = INSCRIPT_TEMPLATE_DOLLAR,
                                  ['{'] = INSCRIPT_START},
};

/* Each ${...} open at the cursor counts the '{' its code left open, so the '}'
   that closes it is told from a '}' of its code. */
typedef TypedArray(size_t) script_substs;

/* "open" holds the ( { and ternary ? still open: 'k' is the ( of
   if/while/for/with, 'p' another (, 'b' a block, 'o' an object, '?' a ?.
   "closed" is the last ) or } closed, and "colon" the kind of a { after the
   last ':' (a label or case gives 'b'). */
typedef struct {
  TypedArray(char) open;
  char closed;
  char colon;
  /* "last" is the last byte not in a blank, comment or division */
  const char *last;
  const char *before_word; /* this byte comes before the word ending at last */
  const char *scanned; /* this "last" has its markup or entity scan cached */
  hts_boolean scanned_operator; /* is "scanned" an operator? */
  hts_boolean line_start;       /* has this line no code byte yet? */
  hts_boolean html_comment;     /* is the cursor in a <!-- or --> line? */
  hts_boolean division;         /* does a division sign follow "last"? */
  hts_boolean entities; /* is it a handler or javascript: URL, which decodes
                           entities? */
} script_brackets;

/* The helpers below drive the parser's automaton locals through this view. */
typedef struct {
  const int *inscript;             /* nonzero while inside a script body */
  const hts_boolean *css_file;     /* is the whole document a stylesheet? */
  const int *incss;                /* is the body CSS rather than JavaScript? */
  const hts_boolean *js_literals;  /* is the body JavaScript? */
  INSCRIPT *pos;                   /* current state */
  script_substs *substs;           /* the ${...} the cursor is in */
  script_brackets *brackets;       /* the ( { and ? the cursor is in */
  const char **html;               /* parse cursor */
  const char *const *body;         /* the first byte of the script body */
} script_automate;

/* Can the '/' at "slash" start a regex rather than a division? It can at the
   body start, after an operator or punctuator, and after a keyword such as
   return or in. After ) ] } a name, a number, x++ or x-- it stays a division,
   and so it does in markup a script holds: after the '>' of a tag, and in </.
   The exceptions are the ) of if (...) and the } of a block, given by "closed"
   (see script_brackets). b->last is the code byte before "slash", past blanks
   and comments, or NULL. Reads only the bytes from "body" up to "slash". Known
   limit: a division after yield, await or of used as a plain name reads as a
   regex, and so does one after the body of a function or class expression.
   A regex compared with < or > right after markup-like text, as in a</re/,
   n-->/re/ or y<b>/re/, reads as a division. */
static hts_boolean js_slash_opens_regex(const char *slash, const char *body,
                                        script_brackets *b, char closed);

/* Record in "b" the code byte at "at": push ( { and ?, pop ) } and the ? of
   ?. ?? and of a ternary's ':'. Reads the bytes from "body" up to "at", and the
   one after a '.'. */
static void js_track_bracket(script_brackets *b, const char *at,
                             const char *body);

/* How long is the UTF-8 JavaScript space or line terminator at "p", or 0? */
static size_t js_space_length(const unsigned char *const p) {
  if (p[0] == 0xC2 && p[1] == 0xA0)
    return 2;
  if ((p[0] == 0xE1 && p[1] == 0x9A && p[2] == 0x80) ||
      (p[0] == 0xE2 && p[1] == 0x80 &&
       ((p[2] >= 0x80 && p[2] <= 0x8A) || p[2] == 0xA8 || p[2] == 0xA9 ||
        p[2] == 0xAF)) ||
      (p[0] == 0xE2 && p[1] == 0x81 && p[2] == 0x9F) ||
      (p[0] == 0xE3 && p[1] == 0x80 && p[2] == 0x80) ||
      (p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF))
    return 3;
  return 0;
}

/* Is "at" in a UTF-8 space? It reads no byte before "body". */
static hts_boolean js_in_space(const char *const at, const char *const body) {
  size_t k;

  if ((unsigned char) *at < 0x80)
    return HTS_FALSE;
  for (k = 0; k < 3 && k <= (size_t) (at - body); k++) {
    if (js_space_length((const unsigned char *) at - k) > k)
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Can byte "c" be part of a JavaScript name? Above 127 it may be Unicode. */
static hts_boolean js_is_name_byte(const unsigned char c) {
  return hts_isalnum(c) || c == '_' || c == '$' || c >= 0x80;
}

/* How long is the character reference at "v", which starts with '&', or 0 if
   there is none? Sets "*sharp" when it decodes to '#'. */
static size_t html_reference_length(const hts_span v, hts_boolean *sharp) {
  char ref[64];
  char decoded[sizeof(ref)];
  size_t n;

  for (n = 1; n < v.len && v.p[n] != ';'; n++) {
    if (v.p[n] == '&')
      return 0;
  }
  if (n >= v.len || n + 1 >= sizeof(ref))
    return 0;
  memcpy(ref, v.p, n + 1);
  ref[n + 1] = '\0';
  if (hts_unescapeEntities(ref, HTS_BUF(decoded)) != 0 ||
      strcmp(ref, decoded) == 0)
    return 0;
  *sharp = strcmp(decoded, "#") == 0;
  return n + 1;
}

/* Is "v", read from template text, still template text up to its end or its
   fragment? A ${...} or a closing backtick there makes it a value the script
   computes at run time. The script reads the raw bytes, and the browser
   decodes the references in them before it finds the fragment. */
static hts_boolean js_template_text_only(const hts_span v) {
  INSCRIPT pos = INSCRIPT_TEMPLATE;
  size_t ref_end = 0;
  size_t i;

  for (i = 0; i < v.len; i++) {
    const unsigned char c = (unsigned char) v.p[i];
    int next;

    if (c == '&' && i >= ref_end) {
      hts_boolean sharp = HTS_FALSE;
      const size_t len =
          html_reference_length(hts_span_at(v.p + i, v.len - i), &sharp);

      if (sharp)
        break;
      ref_end = i + len;
    }
    // the browser never sends the fragment
    if (c == '#' && i >= ref_end)
      break;
    next = inscript_table[pos][c] != INSCRIPT_DEFAULT
               ? inscript_table[pos][c]
               : inscript_table[pos][INSCRIPT_ANY_CHAR];

    if (next == INSCRIPT_START)
      return HTS_FALSE;
    pos = (INSCRIPT) next;
  }
  return HTS_TRUE;
}

/* Feed the current *html byte to the automaton. No-op outside a script body. */
static void hts_automate_lookup(const script_automate *aut) {
  if (*aut->inscript) {
    const unsigned char c = (unsigned char) **aut->html;
    INSCRIPT from = *aut->pos;
    int next;
    script_brackets *const b = aut->brackets;
    const hts_boolean js = *aut->js_literals && !*aut->incss;
    /* LF, CR, and the last byte of U+2028 or U+2029 end a line */
    const hts_boolean eol =
        c == '\n' || c == '\r' ||
        ((c == 0xA8 || c == 0xA9) && *aut->html - *aut->body >= 2 &&
         (unsigned char) (*aut->html)[-1] == 0x80 &&
         (unsigned char) (*aut->html)[-2] == 0xE2);
    hts_boolean comment_ends = HTS_FALSE;

    /* In JavaScript, <!-- comments out the rest of its line, and so does a
       --> at the start of a line. That line opens no regex, template or
       bracket, and it leaves "last" alone. A quote or comment it opens ends
       with it. */
    if (js) {
      if (eol) {
        comment_ends = b->html_comment;
        b->html_comment = HTS_FALSE;
        b->line_start = HTS_TRUE;
      } else if ((from == INSCRIPT_START || from == INSCRIPT_SLASH) &&
                 ((c == '<' && strncmp(*aut->html + 1, "!--", 3) == 0) ||
                  (c == '-' && b->line_start &&
                   strncmp(*aut->html + 1, "->", 2) == 0))) {
        b->html_comment = HTS_TRUE;
      }
    }
    /* In a stylesheet only '/' '*' opens a comment, so read the next byte
       afresh (#139, #2712). Not in <style>, which can run over javascript. */
    if (from == INSCRIPT_SLASH && c != '*' && *aut->css_file) {
      from = INSCRIPT_START;
    }
    next = inscript_table[from][c];
    if (next == INSCRIPT_DEFAULT) {
      next = inscript_table[from][INSCRIPT_ANY_CHAR];
    }
    assertf(next > INSCRIPT_DEFAULT && next < INSCRIPT_NSTATES);
    /* a line terminator ends a // comment, and it ends a regex too, because no
       regex spans a line, so it undoes a '/' misread as one */
    if (comment_ends ||
        (js && eol &&
         (from == INSCRIPT_SLASHSLASH || from == INSCRIPT_SLASH_REGEX ||
          from == INSCRIPT_REGEX || from == INSCRIPT_REGEX_CLASS ||
          from == INSCRIPT_ANTISLASH_IN_REGEX ||
          from == INSCRIPT_ANTISLASH_IN_REGEX_CLASS)))
      next = INSCRIPT_START;
    /* CSS and a non-JavaScript script have neither regex nor template */
    if (next == INSCRIPT_SLASH && js && !b->html_comment &&
        js_slash_opens_regex(*aut->html, *aut->body, b, b->closed)) {
      next = INSCRIPT_SLASH_REGEX;
    } else if (next == INSCRIPT_TEMPLATE && (!js || b->html_comment)) {
      next = INSCRIPT_START;
    }
    /* track each ${ until the '}' that pairs with it */
    if (from == INSCRIPT_TEMPLATE_DOLLAR && c == '{') {
      /* when memory runs out, the ${ stays text */
      if (!TypedArrayPush(*aut->substs, 0))
        next = INSCRIPT_TEMPLATE;
    } else if (TypedArraySize(*aut->substs) != 0 && !b->html_comment &&
               (from == INSCRIPT_START || from == INSCRIPT_SLASH)) {
      size_t *const braces =
          &TypedArrayAt(*aut->substs, TypedArraySize(*aut->substs) - 1);

      if (c == '{') {
        (*braces)++;
      } else if (c == '}') {
        if (*braces != 0) {
          (*braces)--;
        } else {
          TypedArraySize(*aut->substs)--;
          next = INSCRIPT_TEMPLATE;
        }
      }
    }
    if (from == INSCRIPT_SLASH && next == INSCRIPT_START && js &&
        !b->html_comment && !comment_ends)
      b->division = HTS_TRUE;
    if ((from == INSCRIPT_START || from == INSCRIPT_SLASH) &&
        next != INSCRIPT_TEMPLATE && js && !b->html_comment &&
        strchr("(){}?.:", c) != NULL && c != '\0') {
      js_track_bracket(b, *aut->html, *aut->body);
    }
    /* remember the last code byte, so that a comment reads as a blank */
    if (js && !b->html_comment && next == INSCRIPT_START && !is_realspace(c) &&
        from != INSCRIPT_COMMENT2 && !js_in_space(*aut->html, *aut->body)) {
      const char *const prev = b->last;

      if (!(js_is_name_byte(c) && prev != NULL && prev + 1 == *aut->html &&
            js_is_name_byte((unsigned char) *prev)))
        b->before_word = prev;
      b->last = *aut->html;
      b->line_start = HTS_FALSE;
      b->division = HTS_FALSE;
    }
    /* A raw LF, CR or FF ends a CSS string, and '\' CR LF escapes one
       newline. */
    if (*aut->css_file) {
      if ((c == '\n' || c == '\r' || c == '\f') &&
          (from == INSCRIPT_INQUOTE || from == INSCRIPT_INQUOTE2)) {
        next = INSCRIPT_START;
      } else if (c == '\r' && (*aut->html)[1] == '\n' &&
                 (from == INSCRIPT_ANTISLASH_IN_QUOTE ||
                  from == INSCRIPT_ANTISLASH_IN_QUOTE2)) {
        next = from;
      }
    }
    *aut->pos = (INSCRIPT) next;
  }
}

/* Contract in htsparse.h. */
const char *hts_dirty_attr_name(const char *quote, const char *tag_start,
                                const char **nend) {
  const char *a = quote - 1;
  while (a > tag_start && is_taborspace(*a))
    a--;
  if (a == tag_start || *a != '=')
    return NULL;
  a--;
  while (a > tag_start && is_taborspace(*a))
    a--;
  *nend = a + 1;
  while (a > tag_start && *a != '=' && *a != '\"' && *a != '\'' &&
         !is_realspace(*a))
    a--;
  a++;
  // a name starting right after '<' is the tag name, not an attribute
  return a < *nend && a > tag_start + 1 ? a : NULL;
}

/* Attribute names that never hold a link. */
const char *const hts_nodetect[] = {
    "accept-charset", "accesskey", "action",   "align",    "alt",     "axes",
    "axis",           "char",      "charset",  "cite",     "class",   "classid",
    "code",           "color",     "datetime", "dir",      "enctype", "face",
    "height",         "id",        "lang",     "language", "media",   "method",
    "name",           "prompt",    "scheme",   "size",     "style",   "target",
    "title",          "type",      "valign",   "version",  "width",   ""};

const char *const hts_main_mime[] = {"application", "audio", "image", "message",
                                     "multipart",   "text",  "video", ""};

/* Is this attribute a framework binding (Vue :x, v-x, @x, Angular [x], (x),
   Alpine x-bind:x)? Its value is a JavaScript expression, never a URL. */
static hts_boolean hts_attr_is_js_binding(const char *name, const char *nend) {
  static const char *const prefixes[] = {":",  "@",       "[",     "(",
                                         "v-", "x-bind:", "x-on:", NULL};
  const size_t len = (size_t) (nend - name);
  int i;

  for (i = 0; prefixes[i] != NULL; i++) {
    const size_t l = strlen(prefixes[i]);

    if (len > l && hts_strncasecmp(name, prefixes[i], l) == 0)
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* At most one row matches at a byte, because each name must be followed by
   '=', so row order does not matter. */
const hts_attr hts_attrs[] = {
    {"archive", HTS_ATTR_LINK},
    {"background", HTS_ATTR_LINK},
    {"data", HTS_ATTR_LINK}, // OBJECT
    {"data-src", HTS_ATTR_LINK},
    {"data-srcset", HTS_ATTR_LINK},
    {"dynsrc", HTS_ATTR_LINK},
    {"lowsrc", HTS_ATTR_LINK},
    {"profile", HTS_ATTR_LINK}, // META
    {"src", HTS_ATTR_LINK},
    {"srcset", HTS_ATTR_LINK}, // HTML5 responsive images
    {"swurl", HTS_ATTR_LINK},
    {"url", HTS_ATTR_LINK},
    {"usemap", HTS_ATTR_LINK},
    {"longdesc", HTS_ATTR_LINK},
    {"xlink:href", HTS_ATTR_LINK}, // XML, SVG
    {"poster", HTS_ATTR_LINK},     // HTML5
    {"hotspot", HTS_ATTR_HOTSPOT},
    {"content", HTS_ATTR_REFRESH},
    {"action", HTS_ATTR_LEAVE},
    // The parser also takes any other onXxx= with an upper case X.
    {"onAbort", HTS_ATTR_EVENT},
    {"onBlur", HTS_ATTR_EVENT},
    {"onChange", HTS_ATTR_EVENT},
    {"onClick", HTS_ATTR_EVENT},
    {"onDblClick", HTS_ATTR_EVENT},
    {"onDragDrop", HTS_ATTR_EVENT},
    {"onError", HTS_ATTR_EVENT},
    {"onFocus", HTS_ATTR_EVENT},
    {"onKeyDown", HTS_ATTR_EVENT},
    {"onKeyPress", HTS_ATTR_EVENT},
    {"onKeyUp", HTS_ATTR_EVENT},
    {"onLoad", HTS_ATTR_EVENT},
    {"onMouseDown", HTS_ATTR_EVENT},
    {"onMouseMove", HTS_ATTR_EVENT},
    {"onMouseOut", HTS_ATTR_EVENT},
    {"onMouseOver", HTS_ATTR_EVENT},
    {"onMouseUp", HTS_ATTR_EVENT},
    {"onMove", HTS_ATTR_EVENT},
    {"onReset", HTS_ATTR_EVENT},
    {"onResize", HTS_ATTR_EVENT},
    {"onSelect", HTS_ATTR_EVENT},
    {"onSubmit", HTS_ATTR_EVENT},
    {"onUnload", HTS_ATTR_EVENT},
    {"style", HTS_ATTR_STYLE},
    {NULL, HTS_ATTR_LINK},
};

const hts_attr *hts_attr_match(const char *html, const char prevc,
                               hts_boolean scripts, int *value) {
  int i;

  *value = 0;
  if (prevc != '<' && !is_space(prevc))
    return NULL;
  for (i = 0; hts_attrs[i].name != NULL; i++) {
    const hts_attr *const at = &hts_attrs[i];

    if (!scripts && (at->kind == HTS_ATTR_EVENT || at->kind == HTS_ATTR_STYLE))
      continue;
    *value = at->kind == HTS_ATTR_HOTSPOT
                 ? __rech_tageqbegdigits(html, at->name)
                 : __rech_tageq(html, at->name);
    if (*value != 0)
      return at;
  }
  return NULL;
}

/* Is the attribute name [name, nend) one whose value is never a link, a
   hts_nodetect word or an xmlns declaration? Returns the word, or NULL. */
static const char *hts_dirty_attr_refused(const char *name, const char *nend) {
  int i;
  for (i = 0; strnotempty(hts_nodetect[i]); i++) {
    const char *end = name;
    if (hts_skip_prefix_ci(&end, hts_nodetect[i]) && end == nend)
      return hts_nodetect[i];
  }
  if (hts_skip_prefix_ci(&name, "xmlns") && (name == nend || *name == ':'))
    return "xmlns";
  return NULL;
}

/* Contract in htsparse.h. Resolves the owning attribute itself, since
   intag_startattr is unreliable mid-tag. */
hts_boolean hts_dirty_attr_detectable(const char *quote,
                                      const char *tag_start) {
  const char *nend;
  const char *name = hts_dirty_attr_name(quote, tag_start, &nend);
  return name != NULL && hts_dirty_attr_refused(name, nend) == NULL;
}

/* Advance the cursor by 'steps' bytes, feeding each to the automaton. */
static void hts_automate_increment(const script_automate *aut, int steps) {
  while (steps > 0) {
    (*aut->html)++;
    hts_automate_lookup(aut);
    steps--;
  }
}

/* Percent-encode what lets a footer value leave its comment (#165), text or
   quoted attribute, and with 'url' blanks and controls for an unquoted one. */
static const char *html_inline_safe(const char *src, hts_buf dst,
                                    const hts_boolean url) {
  static const char hex[] = "0123456789ABCDEF";
  size_t i, j;

  for (i = 0, j = 0; src[i] != '\0' && j + 4 < dst.size; i++) {
    const unsigned char c = (unsigned char) src[i];

    if (c == '<' || c == '>' || c == '"' || c == '\'' || (url && c <= ' ')) {
      dst.p[j++] = '%';
      dst.p[j++] = hex[c / 16];
      dst.p[j++] = hex[c % 16];
    } else {
      dst.p[j++] = (char) c;
    }
  }
  dst.p[j] = '\0';
  return dst.p;
}

/* Copies the first max bytes of the page text s into buf for a debug line,
   with a URL login masked, or "(hidden)" when a login cannot be told apart. */
static const char *text_excerpt(httrackp *opt, hts_buf buf, hts_span s,
                                size_t max) {
  char *copy = hts_span_dup(s);
  const char *shown;

  buf.p[0] = '\0';
  if (copy == NULL)
    return buf.p;
  shown = url_nologin(opt, copy);
  if (shown == copy && jump_protocol_const(copy) == copy &&
      strchr(copy, '@') != NULL)
    shown = "(hidden)";
  hts_buf_catn(buf, shown, max);
  freet(copy);
  return buf.p;
}

/* What the link a tag attribute holds stands for. */
typedef enum hts_link_role {
  HTS_LINK_PLAIN = 0,        /* a link to fetch */
  HTS_LINK_APPLET_CODE = -1, /* applet code=, a class name */
  HTS_LINK_BASE = 2,         /* base href= or xml:base= */
  HTS_LINK_CODEBASE = -2     /* applet codebase= */
} hts_link_role;

/* Does the link set the base later links resolve against? */
static hts_boolean link_role_is_base(const hts_link_role role) {
  return role == HTS_LINK_BASE || role == HTS_LINK_CODEBASE;
}

/* The old attribute walk, for a nested tag (see parse_state's nested). Step
   from the attribute at s to the next one of its tag, or to the '>' that
   closes the tag. Return end when s is that '>', or when the page runs out
   first. The page holds no NUL, because htsparse() turns each into a space. */
static const char *tag_attr_next(const char *s, const char *const end) {
  if (s >= end || *s == '>')
    return end;
  // the name owns its first byte, even a '='
  do {
    s++;
  } while (s < end && *s != '=' && *s != '/' && *s != '>' && !is_realspace(*s));
  while (s < end && is_realspace(*s))
    s++;
  if (s < end && *s == '=') {
    do {
      s++;
    } while (s < end && is_realspace(*s));
    if (s < end && (*s == '"' || *s == '\'')) {
      const char quote = *s++;

      while (s < end && *s != quote)
        s++;
      if (s < end && *s == quote)
        s++;
    } else {
      while (s < end && *s != '>' && !is_realspace(*s))
        s++;
    }
  }
  while (s < end && (is_realspace(*s) || *s == '/'))
    s++;
  return s;
}

/* Return the next attribute after the one at s called name, or the tag's '>'
   if that comes first (a NULL name asks for the '>'), or end for neither. */
static const char *tag_attr_find(const char *s, const char *const end,
                                 const char *const name) {
  do {
    s = tag_attr_next(s, end);
  } while (s < end && *s != '>' && (name == NULL || !rech_tageq(s, name)));
  return s;
}

/* Return the page's decode charset, or NULL when conversion is off. It
   sets *declared to FALSE for the iso-8859-1 guess. */
static const char *page_charset(const htsmoduleStruct *str,
                                hts_boolean *declared) {
  const char *const charset = str->page_charset_;

  if (charset == NULL) {
    *declared = HTS_FALSE;
    return NULL;
  }
  *declared = *charset != '\0' ? HTS_TRUE : HTS_FALSE;
  return *declared ? charset : "iso-8859-1";
}

/* Is s exactly an HTTP method token, in any case? XHR.open's first argument
   is a method, not a URL (#218). */
static hts_boolean is_http_method(hts_span s) {
  static const char *const methods[] = {"GET",    "POST",  "PUT",
                                        "DELETE", "HEAD",  "OPTIONS",
                                        "PATCH",  "TRACE", NULL};

  return hts_span_index_ci(s, methods) >= 0;
}

/* Does s open with a scheme we fetch, then "//" and a host? A bare "https:"
   is a protocol name in code, not a link. */
static hts_boolean dirty_scheme_names_host(const char *s) {
  static const char *const schemes[] = {"http:", "ftp:",
#if HTS_USEOPENSSL
                                        "https:",
#endif
                                        NULL};
  size_t i;

  for (i = 0; schemes[i] != NULL; i++) {
    const char *rest = s;

    if (hts_skip_prefix_ci(&rest, schemes[i]))
      return rest[0] == '/' && rest[1] == '/' && rest[2] != '\0' &&
             strchr("/\\ \t\r\n\v\f", rest[2]) == NULL;
  }
  return HTS_FALSE;
}

/* Contract in htsparse.h. */
hts_boolean hts_dirty_link_is_url(httrackp *opt, hts_span str, char lastc,
                                  hts_boolean inscript) {
  char BIGSTK tempo[HTS_URLMAXSIZE * 2];
  char type[256];
  hts_boolean url_ok = HTS_FALSE;
  hts_boolean had_fragment_or_query;
  char *a;

  /* The parser never offers more, and a caller that does gets no verdict
     rather than an aborted process. */
  if (str.len >= HTS_URLMAXSIZE || !hts_buf_put_span(HTS_BUF(tempo), str))
    return HTS_FALSE;
  type[0] = '\0';

  /* A space is suspicious outside script code */
  if (strchr(tempo, ' ') != NULL && !inscript)
    return HTS_FALSE;

  /* Ask before the cut destroys the evidence and unescape_amp forges it. */
  had_fragment_or_query = link_dir_has_fragment_or_query(tempo);

  unescape_amp(tempo);

  /* Cut at the fragment or the query */
  if ((a = strchr(tempo, '#')) != NULL)
    *a = '\0';
  if ((a = strchr(tempo, '?')) != NULL)
    *a = '\0';

  /* No special characters allowed */
  if (!strnotempty(tempo))
    return HTS_FALSE;
  if (strchr(tempo, '*') || strchr(tempo, '<') || strchr(tempo, '>') ||
      strchr(tempo, ',')     /* list of files ? */
      || strchr(tempo, '\"') /* potential parsing bug */
      || strchr(tempo, '\'') /* potential parsing bug */
  )
    return HTS_FALSE;
  if (tempo[0] == '.' && hts_isalnum((unsigned char) tempo[1])) // ".gif"
    return HTS_FALSE;

  // a trailing '+' concatenates, so only an extension speaks for the string
  if (lastc != '+') {
    if (dirty_scheme_names_host(tempo))
      url_ok = HTS_TRUE;
    else if (hts_lastchar(tempo) == '/') {
      /* A trailing slash alone is no evidence inside a script, where "/" and
         "image/" are ordinary strings. A blank means prose, a byte RFC 3986
         forbids in a path (those not refused above) means a regex such as
         "/[0-9]+/", and a colon
         before the first slash means a scheme with no host. The host of a
         "//host/" link may hold brackets. */
      const char *const path = tempo[0] == '/' && tempo[1] == '/'
                                   ? tempo + 2 + strcspn(tempo + 2, "/")
                                   : tempo;

      if (inscript && strpbrk(path, " []\\^|{}`") == NULL &&
          memchr(tempo, ':', strcspn(tempo, "/")) == NULL &&
          (had_fragment_or_query || link_dir_is_multisegment(tempo)))
        url_ok = HTS_TRUE;
    }
  }
  // a recognized extension names a file
  if (!url_ok) {
    if (get_httptype_sized(opt, type, sizeof(type), tempo,
                           0)) // recognized type
      url_ok = HTS_TRUE;
    else if (is_dyntype(hts_fil_ext(tempo))) // php, cgi, asp
      url_ok = HTS_TRUE;
    // but not foobar@aol.com
    if (strchr(tempo, '@'))
      url_ok = HTS_FALSE;
  }
  return url_ok;
}

/* Can the byte before "at" continue a name, making the keyword the tail of a
   longer one? A dot glues, because the ".xxx" rows above own property names. */
static hts_boolean js_glues_keyword(const char *at, const char *buffer) {
  const unsigned char *const p = (const unsigned char *) at;
  const unsigned char c = (unsigned char) html_prevc(at, buffer);
  const size_t before = (size_t) (at - buffer);

  if (c < 0x80)
    return hts_isalnum((unsigned char) c) || c == '_' || c == '$' || c == '.';
  /* Above 127 a name may be Unicode, so only a space ends one. This is every
     space the language reads as one: U+00A0 (or a lone 0xA0 where the page is
     not UTF-8, since no continuation byte follows an ASCII one), U+1680,
     U+2000..200A, U+2028, U+2029, U+202F, U+205F, U+3000 and U+FEFF. */
  if (c == 0xA0 && (before < 2 || p[-2] == 0xC2 || p[-2] < 0x80))
    return HTS_FALSE;
  if (before >= 3 && ((p[-3] == 0xE2 && p[-2] == 0x80 &&
                       (c <= 0x8A || c == 0xA8 || c == 0xA9 || c == 0xAF)) ||
                      (p[-3] == 0xE1 && p[-2] == 0x9A && c == 0x80) ||
                      (p[-3] == 0xE2 && p[-2] == 0x81 && c == 0x9F) ||
                      (p[-3] == 0xE3 && p[-2] == 0x80 && c == 0x80) ||
                      (p[-3] == 0xEF && p[-2] == 0xBB && c == 0xBF)))
    return HTS_FALSE;
  return HTS_TRUE;
}

/* CSS continues an ident across "-", and across U+1680 and U+FEFF, which the
   language above reads as spaces. So image-url( is a function of its own and
   its argument is never a url-token (CSS Syntax 3, #1754). */
static hts_boolean css_glues_keyword(const char *at, const char *buffer) {
  const unsigned char *const p = (const unsigned char *) at;
  const size_t before = (size_t) (at - buffer);

  if (html_prevc(at, buffer) == '-')
    return HTS_TRUE;
  if (before >= 3 && p[-3] == 0xE1 && p[-2] == 0x9A && p[-1] == 0x80)
    return HTS_TRUE; /* U+1680 */
  if (before >= 3 && p[-3] == 0xEF && p[-2] == 0xBB && p[-1] == 0xBF)
    return HTS_TRUE; /* U+FEFF */
  return js_glues_keyword(at, buffer);
}

/* Contract in htsparse.h; indexed so no pointer leaves the buffer. */
hts_boolean hts_js_quote_is_import_arg(const char *quote, const char *buffer) {
  static const char kw[] = "import";
  const size_t kwlen = sizeof(kw) - 1;
  size_t i;

  if (quote == NULL || buffer == NULL || quote <= buffer)
    return HTS_FALSE;
  i = (size_t) (quote - buffer);
  while (i != 0 && is_realspace(buffer[i - 1]))
    i--;
  if (i == 0 || buffer[i - 1] != '(')
    return HTS_FALSE;
  i--;
  while (i != 0 && is_realspace(buffer[i - 1]))
    i--;
  if (i < kwlen || memcmp(buffer + i - kwlen, kw, kwlen) != 0)
    return HTS_FALSE;
  i -= kwlen;
  return !js_glues_keyword(buffer + i, buffer);
}

/* Is the entity name body[j..i) one of &lt; &gt; or &amp;, an operator? */
static hts_boolean js_entity_is_operator(const char *body, size_t j, size_t i) {
  static const char *const operators[] = {"lt",  "LT",  "gt",  "GT", "amp",
                                          "AMP", "#60", "#62", "#38"};
  static const char *const hex_operators[] = {"#x3c", "#x3e", "#x26"};
  const hts_span name = hts_span_at(body + j, i - j);
  size_t k;

  for (k = 0; k < sizeof(operators) / sizeof(operators[0]); k++) {
    if (hts_span_eq(name, hts_span_of(operators[k])))
      return HTS_TRUE;
  }
  for (k = 0; k < sizeof(hex_operators) / sizeof(hex_operators[0]); k++) {
    if (hts_span_eq_ci(name, hts_span_of(hex_operators[k])))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Where does the entity name ending at body[i - 1] start, or 0 when no '&'
   comes before it? It scans back at most "max" bytes. */
static size_t js_entity_start(const char *body, size_t i, const size_t max) {
  size_t j = i;

  while (j != 0 && i - j < max &&
         (hts_isalnum((unsigned char) body[j - 1]) || body[j - 1] == '#'))
    j--;
  return j != 0 && body[j - 1] == '&' ? j : 0;
}

/* Does body[0..i) end with an HTML entity such as &quot; or &#39;, other
   than one of an operator? */
static hts_boolean js_ends_entity(const char *body, size_t i) {
  const size_t j = js_entity_start(body, i - 1, (size_t) -1);

  /* &lt; &gt; and &amp; decode to an operator, which a regex may follow */
  return j != 0 && !js_entity_is_operator(body, j, i - 1);
}

/* Does body[0..i) end with "word", not glued to a name before it? */
static hts_boolean js_ends_word(const char *body, size_t i,
                                const char *const word) {
  const size_t n = strlen(word);

  return i >= n && memcmp(body + i - n, word, n) == 0 &&
         !js_glues_keyword(body + i - n, body);
}

/* Is the '>' or ';' at body[i - 1] an operator rather than the end of a tag
   or of an entity? Each call scans back, so the caller caches the verdict. */
static hts_boolean js_markup_end_is_operator(const char *body, size_t i) {
  if (body[i - 1] == '>') {
    size_t j = i - 1;

    /* a '>' that ends a tag such as <a href=x> or a "-->" is no operator */
    if (j != 0 && (body[j - 1] == '=' || body[j - 1] == '-'))
      return body[j - 1] == '=';
    /* stopping at the previous '>' keeps the scan linear */
    while (j != 0 && body[j - 1] != '<' && body[j - 1] != '>' &&
           body[j - 1] != '\n')
      j--;
    return j == 0 || body[j - 1] != '<' ||
           !(hts_isalpha((unsigned char) body[j]) || body[j] == '/' ||
             body[j] == '!');
  }
  /* in a handler, the ';' of &quot; is no operator: f(&quot;/a&quot;) */
  return !js_ends_entity(body, i);
}

/* The contract is at the declaration, and indexing keeps reads in the body. */
static hts_boolean js_slash_opens_regex(const char *slash, const char *body,
                                        script_brackets *const b,
                                        const char closed) {
  const char *const last = b->last;
  /* an expression may follow these keywords */
  static const char *const keywords[] = {
      "await", "case", "delete", "do",    "else",   "in",   "instanceof",
      "new",   "of",   "return", "throw", "typeof", "void", "yield"};
  size_t i;
  size_t k;
  char c;

  if (last == NULL || last < body || last >= slash || b->division)
    return HTS_TRUE;
  i = (size_t) (last + 1 - body);
  c = body[i - 1];
  if (c == ')')
    return closed == 'k';
  if (c == '}')
    return closed == 'b';
  /* a doubled one is the x++ before a division, or the {{/if}} of a template */
  if (c == '+' || c == '-' || c == '{')
    return i < 2 || body[i - 2] != c;
  /* a comment run keeps "last", so scan back once per "last", not per '/' */
  if (c == '>' || c == ';') {
    if (b->scanned != last) {
      b->scanned = last;
      b->scanned_operator = js_markup_end_is_operator(body, i);
    }
    /* &lt; right before the '/' is the < of an end tag, as in </ */
    return b->scanned_operator &&
           !(c == ';' && body + i == slash && i >= 4 &&
             (hts_strncasecmp(body + i - 4, "&lt;", 4) == 0 ||
              hts_strncasecmp(body + i - 4, "#60;", 4) == 0 ||
              hts_strncasecmp(body + i - 4, "x3c;", 4) == 0));
  }
  /* A handler or javascript: URL decodes &lt, &#60 and the other operator
     entities with no ';' unless a name byte or '=' follows, and "last" is
     followed by neither. */
  if (b->entities && hts_isalnum((unsigned char) c)) {
    const size_t j = js_entity_start(body, i, 4);

    /* &lt, &#60 or &#x3c right before the '/' is the < of an end tag */
    if (j != 0 && js_entity_is_operator(body, j, i))
      return body + i != slash || !(body[j] == 'l' || body[j] == 'L' ||
                                    c == '0' || c == 'c' || c == 'C');
  }
  /* a '<' right before the '/' opens an end tag such as </a> */
  if (c == '<')
    return body + i != slash;
  if (c != '\0' && strchr("(,=:[!&|?;*%^~", c) != NULL)
    return HTS_TRUE;
  /* keywords end in these */
  if (c < 'a' || c > 'z' || strchr("defnotw", c) == NULL)
    return HTS_FALSE;
  for (k = 0; k < sizeof(keywords) / sizeof(keywords[0]); k++) {
    if (hts_lastchar(keywords[k]) == c && js_ends_word(body, i, keywords[k]))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

static void js_track_bracket(script_brackets *const b, const char *const at,
                             const char *const body) {
  static const char *const statement_parens[] = {"if", "while", "for", "with"};
  /* keywords that js_slash_opens_regex() counts as operators */
  static const char *const block_keywords[] = {"else", "do"};
  const char c = *at;
  const size_t n = TypedArraySize(b->open);
  const char top = n != 0 ? TypedArrayAt(b->open, n - 1) : '\0';
  size_t i = (size_t) (at - body);
  size_t k;
  char kind;

  if (c == ')' || c == '}') {
    /* a mismatched one is harmless: ) reads only 'k' and } only 'b' */
    b->closed = top;
    if (n != 0)
      TypedArraySize(b->open)--;
    return;
  }
  /* the second byte of ?. or ?? undoes the ? its first one pushed, but ?.5
     is a ternary */
  if (((c == '.' && !hts_isdigit((unsigned char) at[1])) || c == '?') &&
      i != 0 && body[i - 1] == '?') {
    if (top == '?')
      TypedArraySize(b->open)--;
    return;
  }
  if (c == ':') {
    if (top == '?')
      TypedArraySize(b->open)--;
    b->colon = top == '?' || top == 'o' || top == 'p' || top == 'k' ? 'o' : 'b';
    return;
  }
  if (c != '(' && c != '{' && c != '?')
    return;
  i = b->last != NULL && b->last >= body && b->last < at
          ? (size_t) (b->last + 1 - body)
          : 0;
  if (c == '?') {
    kind = '?';
  } else if (c == '(') {
    kind = 'p';
    /* every keyword checked here ends in a letter */
    for (k = 0; i != 0 && hts_isalpha((unsigned char) body[i - 1]) &&
                k < sizeof(statement_parens) / sizeof(statement_parens[0]);
         k++) {
      if (js_ends_word(body, i, statement_parens[k]))
        kind = 'k';
    }
    /* for await (...) */
    if (i != 0 && body[i - 1] == 't' && js_ends_word(body, i, "await") &&
        b->before_word != NULL && b->before_word >= body &&
        b->before_word < b->last &&
        js_ends_word(body, (size_t) (b->before_word + 1 - body), "for"))
      kind = 'k';
  } else if (i != 0 && body[i - 1] == ':') {
    kind = b->colon;
  } else if (i >= 2 && body[i - 1] == '{' && body[i - 2] == '$') {
    kind = 'o'; /* the code of a ${...} is an expression */
  } else if (i == 0 ||
             (body[i - 1] != '\0' && strchr(";{", body[i - 1]) != NULL) ||
             (i >= 2 && body[i - 1] == '>' && body[i - 2] == '=')) {
    kind = 'b';
  } else {
    /* where an expression may start, a { opens an object literal */
    kind = js_slash_opens_regex(at, body, b, '\0') ? 'o' : 'b';
    /* else and do end in 'e' and 'o' */
    for (k = 0;
         kind == 'o' && i != 0 && (body[i - 1] == 'e' || body[i - 1] == 'o') &&
         k < sizeof(block_keywords) / sizeof(block_keywords[0]);
         k++) {
      if (js_ends_word(body, i, block_keywords[k]))
        kind = 'b';
    }
  }
  /* when memory runs out, the bracket is forgotten and a '/' after its
     closing one stays a division */
  (void) !TypedArrayPush(b->open, kind);
}

/* Is a <script> whose type= attribute holds "type" JavaScript, so that its
   body has regex and template literals? A language= value counts as "text/" +
   value. Unlike is_javascript_mime_type(), this follows the HTML Standard. */
static hts_boolean script_type_is_js(hts_span type,
                                     const hts_boolean language) {
  /* the JavaScript MIME types of the WHATWG MIME Sniffing standard */
  static const char *const types[] = {"module",
                                      "application/ecmascript",
                                      "application/javascript",
                                      "application/x-ecmascript",
                                      "application/x-javascript",
                                      "text/ecmascript",
                                      "text/javascript",
                                      "text/javascript1.0",
                                      "text/javascript1.1",
                                      "text/javascript1.2",
                                      "text/javascript1.3",
                                      "text/javascript1.4",
                                      "text/javascript1.5",
                                      "text/jscript",
                                      "text/livescript",
                                      "text/x-ecmascript",
                                      "text/x-javascript"};
  const hts_span text = hts_span_of("text/");
  hts_span rest = type;
  size_t i;

  /* a parameter such as charset= or the '>' of an unquoted value ends it */
  type = hts_span_trim(hts_span_take_until(&rest, ";>"), HTS_REALSPACES,
                       HTS_REALSPACES);
  if (hts_span_empty(type))
    return HTS_TRUE;
  for (i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
    hts_span t = hts_span_of(types[i]);

    if (language) {
      if (!hts_span_starts_with(t, text))
        continue;
      t = hts_span_skip(t, text.len);
    }
    if (hts_span_eq_ci(type, t))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Does the <script> tag hold JavaScript? */
static hts_boolean script_tag_is_js(const hts_tag *tag) {
  hts_tag_attr at;

  if (hts_tag_find(tag, "type", &at))
    return script_type_is_js(at.value, HTS_FALSE);
  if (hts_tag_find(tag, "language", &at))
    return script_type_is_js(at.value, HTS_TRUE);
  return HTS_TRUE;
}

/* Is this module specifier a URL, or a module id the loader resolves for
   itself? The ESM grammar decides it on the leading bytes: a path begins "/",
   "./" or "../", so ".config/a.js" and "..x.js" are ids, not paths. */
static hts_boolean js_specifier_is_url(const char *s) {
  if (s[0] == '/')
    return HTS_TRUE;
  if (s[0] == '.' && (s[1] == '/' || (s[1] == '.' && s[2] == '/')))
    return HTS_TRUE;
  /* an absolute URL is one too, the way a bare import already takes it */
  return hts_starts_with_ci(s, "http:") || hts_starts_with_ci(s, "https:") ||
         hts_starts_with_ci(s, "ftp:");
}

/* The quote an HTML entity at "s" stands for, or '\0'. Sets "*len", unless
   NULL, to the entity's length when it is one. */
static char html_entity_quote(const char *s, int *len) {
  static const struct {
    const char *name;
    char quote;
  } entities[] = {{"&quot;", '"'}, {"&QUOT;", '"'},  {"&#34;", '"'},
                  {"&#x22;", '"'}, {"&#X22;", '"'},  {"&apos;", '\''},
                  {"&#39;", '\''}, {"&#x27;", '\''}, {"&#X27;", '\''}};

  size_t i;

  // case matters: HTML has &QUOT; but no &APOS;
  for (i = 0; i < sizeof(entities) / sizeof(entities[0]); i++) {
    const size_t n = strlen(entities[i].name);

    if (strncmp(s, entities[i].name, n) == 0) {
      if (len != NULL)
        *len = (int) n;
      return entities[i].quote;
    }
  }
  return '\0';
}

/* Contract in htsparse.h. */
hts_boolean hts_js_scan_link(httrackp *opt, const char *cursor,
                             const char *buffer, hts_boolean in_tag,
                             char tag_lastc, hts_boolean in_css,
                             hts_js_link *link) {
  char expected = '='; // byte that must follow the keyword
  const char *expected_end = ";";
  int can_avoid_quotes = 0;
  char quotes_replacement = '\0';
  int ensure_not_mime = 0;
  // .open(method,url): reject an HTTP-method first arg (#218)
  int ensure_not_method = 0;
  // @import: the quoted token is the URL; a trailing media/supports/layer
  // condition is not part of it
  int is_import = 0;
  // from "./mod.js": an ES module specifier, which must be a path
  int is_specifier = 0;
  const char *a = cursor;
  hts_boolean nc;

  link->offset = 0;
  link->length = 0;
  link->unquoted_end = '\0';
  link->is_module = HTS_FALSE;
  link->escape_parens = HTS_FALSE;
  link->entity_quote = '\0';

  /* Can we parse javascript ? */
  if ((opt->parsejava & HTSPARSE_NO_JAVASCRIPT) != 0)
    return HTS_FALSE;

  if (in_tag)
    expected_end = ";\"\'"; // a href="javascript:doc.location='foo'" ends on
                            // the attribute's quote

  nc = hts_skip_prefix_ci(&a, ".src"); // nom.src="image";
  if (!nc && in_tag && tag_lastc == html_prevc(cursor, buffer))
    nc = hts_skip_prefix_ci(&a, "src"); // onXXX='src="image";'
  if (!nc)
    nc = hts_skip_prefix_ci(&a, ".location"); // document.location="doc"
  if (!nc)
    nc = hts_skip_prefix_ci(&a, ":location"); // javascript:location="doc"
  if (!nc && (nc = hts_skip_prefix_ci(&a, "location")) && // location="doc"
      !hts_isspace((unsigned char) html_prevc(cursor, buffer))) {
    nc = HTS_FALSE;
    a = cursor;
  }
  if (!nc)
    nc = hts_skip_prefix_ci(&a, ".href"); // document.location="doc"
  if (!nc)
    if ((nc = hts_skip_prefix_ci(&a, ".open"))) { // window.open("doc",..
      expected = '(';
      expected_end = "),";   // ends on a comma or the paren
      ensure_not_mime = 1;   // refuse a mime type
      ensure_not_method = 1; // xhr.open: don't grab method
    }
  if (!nc)
    if ((nc = hts_skip_prefix_ci(&a, ".replace"))) { // window.replace("url")
      expected = '(';
      expected_end = ")";
    }
  if (!nc)
    if ((nc = hts_skip_prefix_ci(&a, ".link"))) { // window.link("url")
      expected = '(';
      expected_end = ")";
    }
  if (!nc)
    if ((nc = hts_skip_prefix_ci(&a, ".url"))) { // obj.url("doc")
      expected = '(';
      expected_end = ")";
    }
  /* The guard has to gate the match: a name ending in "url" must leave nc at
     zero, or the default rule takes its assignment as a link. */
  if (!nc &&
      !(in_css ? css_glues_keyword(cursor, buffer)
               : js_glues_keyword(cursor, buffer)) &&
      (nc = hts_skip_prefix_ci(&a, "url"))) { // url(url)
    expected = '(';
    expected_end = ")";
    /* CSS writes url(foo.png) unquoted, but JavaScript's new URL(x) matches
       the same token, so an unquoted operand there rewrites the expression
       itself. */
    can_avoid_quotes = in_css;
    quotes_replacement = ')';
  }
  if (!nc)
    if ((nc = hts_skip_prefix_ci(&a, "import"))) { // import "url"
      if (is_space(*a)) {
        expected = 0; // no char expected
        is_import = 1;
      } else {
        nc = HTS_FALSE;
        a = cursor;
      }
    }
  if (!nc) { // import x from "./mod.js"
    /* The guard has to gate the match: a name merely ending in "from" must
       leave nc at zero, or the default rule takes its assignment as a link.
       A quote before it ends a string, and no import clause starts there. */
    const char before = html_prevc(cursor, buffer);

    if (!js_glues_keyword(cursor, buffer) && before != '"' && before != '\'' &&
        before != '`' && (nc = hts_skip_prefix_ci(&a, "from"))) {
      expected = 0;
      is_specifier = 1;
    }
  }
  if (!nc)
    return HTS_FALSE;

  while (is_realspace(*a))
    a++;
  if ((*a != expected) && expected)
    return HTS_FALSE;
  if (expected)
    a++;
  while (is_realspace(*a))
    a++;
  if ((*a != 34) && (*a != '\'') && (!can_avoid_quotes))
    return HTS_FALSE;

  {
    const char *b, *c;
    int ndelim = 1;    // length of the opening delimiter
    int close_len = 1; // length of the closing delimiter
    int valid_url = 0;
    // a style attribute may quote url() with an entity: url(&quot;a.png&quot;)
    const char entity_quote =
        in_tag && can_avoid_quotes ? html_entity_quote(a, &ndelim) : '\0';

    if (entity_quote != '\0')
      a += ndelim;
    else if ((*a == 34) || (*a == '\''))
      a++;
    else
      ndelim = 0;
    b = a;
    if (entity_quote != '\0') {
      while (*b != 34 && *b != '\'' && *b != '>' && *b != '\0' &&
             html_entity_quote(b, &close_len) != entity_quote)
        b++;
      // a raw quote or '>' ends the attribute before the closing entity
      if (*b == 34 || *b == '\'' || *b == '>')
        return HTS_FALSE;
    } else if (ndelim) {
      while ((*b != 34) && (*b != '\'') && (*b != '\0'))
        b++;
    } else {
      close_len = 0;
      // Bounded scan: a url( not closed within 2 KB is not taken as a link.
      while ((*b != quotes_replacement) && (*b != '\0')) {
        if (b - a >= HTS_URLMAXSIZE * 2)
          return HTS_FALSE;
        b++;
      }
    }
    c = b--;
    // no closing delimiter here (truncated input):
    // Don't scan past the buffer NUL or capture it.
    if (*c != '\0') {
      c += close_len;
      while (*c == ' ')
        c++;
      valid_url = (strchr(expected_end, *c)) || (*c == '\n') || (*c == '\r') ||
                  (is_import && *(b + 1 + close_len) == ' ');
    }
    if (!valid_url)
      return HTS_FALSE;
    // URL end = last char (b), not the delimiter
    c = b;
    if ((int) (c - a + 1) == 0) // nothing between the delimiters
      return HTS_FALSE;
    if (ensure_not_mime) {
      int i = 0;

      while (a != NULL && hts_main_mime[i] != NULL &&
             hts_main_mime[i][0] != '\0') {
        const char *slash = a;

        if (hts_skip_prefix_ci(&slash, hts_main_mime[i]) && *slash == '/') {
          a = NULL;
        }
        i++;
      }
    }
    // XHR.open's "GET" etc. is a method, not a URL
    if (a != NULL && ensure_not_method &&
        is_http_method(hts_span_at(a, (size_t) (c - a + 1))))
      a = NULL;
    // "jquery" names a module the loader resolves, never a file
    if (a != NULL && is_specifier && !js_specifier_is_url(a))
      a = NULL;
    // Check for bogus links (Vasiliy)
    if (a != NULL) {
      const size_t size = c - a + 1;
      size_t i;
      int first = 1;

      for (i = 0; i < size; i++) {
        // A template literal interpolates code here, so this is not a path.
        if (a[i] == '$' && i + 1 < size && a[i + 1] == '{') {
          a = NULL;
          break;
        }
        // Suspicious (in code ?), abort.
        if (a[i] == ',' || a[i] == ';') {
          if (first) {
            a = NULL;
            break;
          }
        }
        // Suspicious, abort.
        else if (a[i] == '"' || a[i] == '\'' || a[i] == '\t' || a[i] == '\r' ||
                 a[i] == '\n') {
          a = NULL;
          break;
        } else if (first && a[i] == '\\' && i + 1 == size) {
          // a lone backslash escapes the closing quote: htsparse() skips both
          a = NULL;
          break;
        } else if (!is_space(a[i])) {
          first = 0;
        }
      }
      // blanks only: htsparse() would take the closing quote for the opening
      if (first)
        a = NULL;
    }
    if (a == NULL)
      return HTS_FALSE;
    link->offset = (int) (a - cursor);
    link->length = (int) (c - a + 1);
    link->unquoted_end =
        can_avoid_quotes && !ndelim ? quotes_replacement : '\0';
    link->escape_parens = can_avoid_quotes ? HTS_TRUE : HTS_FALSE;
    link->entity_quote = entity_quote;
    /* CSS @import hits the same keyword, and module_base is inert in CSS. */
    link->is_module = (is_import || is_specifier) && !in_css;
    return HTS_TRUE;
  }
}

/* Where parse_fetch_meta's link was found. */
typedef struct parse_fetch_flags {
  hts_boolean redirect_stub; /* the page written in place of a redirect */
  hts_boolean meta_refresh;
  hts_boolean opaque; /* inside media, or of a type the parser forced */
  hts_boolean inscript;
  hts_boolean incss;
  hts_boolean tagless_body;
} parse_fetch_flags;

/* How a browser fetches the link found while parsing link ptr. Links in a
   stylesheet or script file compare with the page that loaded that file. */
static void parse_fetch_meta(httrackp *opt, int ptr, hts_fetch_meta *fm,
                             const parse_fetch_flags *flags, int link_frame,
                             hts_fetch_tag *tag_cache, const char *tag_name,
                             const char *attr, const char *fil) {
  const hts_fetch_meta *const page = &heap_at(opt, ptr)->fetch;

  memset(fm, 0, sizeof(*fm));
  if (ptr == 0) { /* a start URL, as if typed in */
    fm->dest = HTS_FETCH_DEST_DOCUMENT;
    fm->site = HTS_FETCH_SITE_NONE;
    fm->user = HTS_TRUE;
    return;
  }
  /* The page written in place of a redirect continues its chain. */
  if (flags->redirect_stub) {
    *fm = *page;
    hts_fetch_through(opt, fm, heap_at(opt, ptr)->adr);
    return;
  }
  /* A refresh navigates whatever frame holds the page. */
  if (flags->meta_refresh)
    fm->dest = (unsigned char) hts_fetch_same_frame(page->dest);
  else if (!flags->opaque && flags->inscript && flags->incss)
    hts_fetch_classify(fm, tag_cache, NULL, attr, fil, HTS_FETCH_DEST_UNKNOWN);
  /* A script body names URLs for code a crawler never runs. */
  else if (!flags->opaque && !flags->inscript && tag_name != NULL)
    hts_fetch_classify(fm, tag_cache, tag_name, attr, fil, link_frame);
  /* A file no known page loaded leaves initiator 0, which sends none. */
  fm->initiator = flags->tagless_body ? page->initiator : ptr;
}

/* Is this raw data-src / data-srcset value a lazy-load placeholder rather
   than a URL? Templates ({{x}}, JSON) and a few placeholder words are. */
static hts_boolean data_attr_is_not_url(hts_span s) {
  static const char *const words[] = {
      "lazy",  "placeholder", "none",  "null",  "undefined",
      "false", "true",        "blank", "empty", NULL};
  hts_span head;

  while (!hts_span_empty(s) && hts_span_first(s) <= ' ')
    s = hts_span_skip(s, 1);
  while (!hts_span_empty(s) && hts_span_last(s) <= ' ')
    s.len--;
  head = hts_span_at(s.p, hts_span_find(s, '?')); /* a query may carry JSON */
  if (hts_span_find_any(head, "{}<>\"") < head.len)
    return HTS_TRUE;
  return hts_span_index_ci(s, words) >= 0;
}

/* Percent-encode '(' and ')' in a link emitted into an unquoted url(...) (CSS
   or JS): a literal ')' closes the token early and the UA mis-parses the value
   (#163). The UA decodes %28/%29 back to the saved-on-disk name. */
static void escape_url_parens(hts_buf s) {
  char BIGSTK buff[HTS_URLMAXSIZE * 2];
  size_t i, j;

  for (i = 0, j = 0; s.p[i] != '\0' && j + 3 < s.size && j + 3 < sizeof(buff);
       i++) {
    if (s.p[i] == '(' || s.p[i] == ')') {
      buff[j++] = '%';
      buff[j++] = '2';
      buff[j++] = s.p[i] == '(' ? '8' : '9';
    } else {
      buff[j++] = s.p[i];
    }
  }
  buff[j] = '\0';
  hts_buf_cpy(s, buff);
}

/* Copy 's' with " ' < > encoded, \ too if script, and & as &amp; if html.
   Returns the length written, or dest.size on overflow. */
static size_t escape_url_quotes_any(const char *const s, hts_buf dest,
                                    const hts_boolean html,
                                    const hts_boolean script) {
  static const char hex[] = "0123456789abcdef";
  size_t i, j = 0;

  if (dest.size == 0)
    return 0;
  for (i = 0; s[i] != '\0'; i++) {
    const unsigned char c = (unsigned char) s[i];
    char out[5];
    size_t n = 1;

    out[0] = (char) c;
    if (c == '"' || c == '\'' || c == '<' || c == '>' ||
        (script && c == '\\')) {
      out[0] = '%';
      out[1] = hex[c / 16];
      out[2] = hex[c % 16];
      n = 3;
    } else if (html && c == '&') {
      memcpy(out, "&amp;", 5);
      n = 5;
    }
    if (n >= dest.size - j) {
      dest.p[j] = '\0';
      return dest.size;
    }
    memcpy(dest.p + j, out, n);
    j += n;
  }
  dest.p[j] = '\0';
  return j;
}

static size_t escape_url_for_script_text(const char *const s, char *const dest,
                                         const size_t size) {
  return escape_url_quotes_any(s, hts_buf_at(dest, size), HTS_FALSE, HTS_TRUE);
}

static size_t escape_url_for_attr(const char *const s, char *const dest,
                                  const size_t size) {
  return escape_url_quotes_any(s, hts_buf_at(dest, size), HTS_TRUE, HTS_FALSE);
}

/* A handler or a write string holds markup inside a script string. */
static size_t escape_url_for_markup_in_script(const char *const s,
                                              char *const dest,
                                              const size_t size) {
  return escape_url_quotes_any(s, hts_buf_at(dest, size), HTS_TRUE, HTS_TRUE);
}

/* The rewritten page htsparse() builds. */
typedef struct parse_sink {
  TypedArray(char) buf;
  /* Latched when buf cannot grow. */
  hts_boolean oom;
  /* Latched when a write would take buf past limit: later writes are dropped
     and the page is saved as rewritten so far. */
  hts_boolean capped;
  size_t limit;
  /* Every write is dropped when the page is not saved as HTML. */
  hts_boolean enabled;
  /* The parser's script state: script text is raw, but a handler and the
     HTML a write string holds are markup. */
  const int *inscript;
  const int *inscript_tag;
  const int *inscriptgen;
} parse_sink;

typedef size_t (*sink_escaper)(const char *const s, char *const dest,
                               const size_t size);

/* Rewriting can turn a three-byte link into a thousand bytes, so a small page
   does not bound its copy. The postprocess callback takes the size as an int.
 */
#define PARSE_SINK_MIN_LIMIT ((LLint) 256 * 1024 * 1024)
#define PARSE_SINK_MAX_RATIO 4

/* Lowered only by a self-test, to cap a crawl without a huge page. */
static LLint sink_min_limit = PARSE_SINK_MIN_LIMIT;

void hts_parse_sink_set_min_limit(const LLint limit) {
  sink_min_limit =
      limit > 0 && limit <= PARSE_SINK_MIN_LIMIT ? limit : PARSE_SINK_MIN_LIMIT;
}

size_t hts_parse_sink_limit(const LLint page_size) {
  if (page_size > INT_MAX / PARSE_SINK_MAX_RATIO)
    return (size_t) INT_MAX;
  if (page_size > sink_min_limit / PARSE_SINK_MAX_RATIO)
    return (size_t) (page_size * PARSE_SINK_MAX_RATIO);
  return (size_t) sink_min_limit;
}

/* Can 'want' more bytes go in under the limit? Latches capped when not. */
static hts_boolean sink_has_room(parse_sink *const sink, const size_t want) {
  const size_t size = TypedArraySize(sink->buf);

  if (!sink->capped && size <= sink->limit && want <= sink->limit - size)
    return HTS_TRUE;
  sink->capped = HTS_TRUE;
  return HTS_FALSE;
}

static void sink_add_n(parse_sink *const sink, const hts_span s) {
  if (!sink->enabled || !sink_has_room(sink, s.len))
    return;
  if (TypedArrayReserve(sink->buf, s.len)) {
    TypedArrayAppend(sink->buf, s.p, s.len);
  } else {
    sink->oom = HTS_TRUE;
  }
}

static void sink_add(parse_sink *const sink, const char *const s) {
  sink_add_n(sink, hts_span_of(s));
}

/* Set the buffer's size, latching oom rather than claiming bytes it lacks. */
static void sink_set_size(parse_sink *const sink, const size_t size) {
  if (size <= TypedArrayCapa(sink->buf)) {
    TypedArraySize(sink->buf) = size;
  } else {
    sink->oom = HTS_TRUE;
  }
}

/* Append 's' through 'escape', which grows a byte to at most 'factor'. */
static void sink_add_escaped(parse_sink *const sink, const char *const s,
                             const sink_escaper escape, const size_t factor) {
  size_t want;

  if (!sink->enabled || sink->capped)
    return;
  want = strlen(s) * factor + 1024;
  if (!sink_has_room(sink, want))
    return;
  if (TypedArrayReserve(sink->buf, want)) {
    TypedArraySize(sink->buf) +=
        escape(s, &TypedArrayTail(sink->buf), TypedArrayRoom(sink->buf));
  } else {
    sink->oom = HTS_TRUE;
  }
}

/* Is the parser inside script or style text, where no entity is decoded? */
static hts_boolean sink_raw_text(const parse_sink *const sink) {
  return *sink->inscript && !*sink->inscript_tag && !*sink->inscriptgen;
}

/* Append 's', with & html-escaped outside raw script text. */
static void sink_add_htmlescaped(parse_sink *const sink, const char *const s) {
  if (sink_raw_text(sink)) {
    sink_add(sink, s);
  } else {
    sink_add_escaped(sink, s, escape_for_html_print, HTS_HTMLESCAPE_MAXEXP);
  }
}

/* Append 's' with & and high bytes html-escaped. Its one caller passes a
   percent-encoded path, so no bare & reaches it. */
static void sink_add_htmlescaped_full(parse_sink *const sink,
                                      const char *const s) {
  sink_add_escaped(sink, s, escape_for_html_print_full,
                   HTS_HTMLESCAPE_FULL_MAXEXP);
}

/* Append the URL piece 's' with " ' < > percent-encoded, and \ too in a script
   string, then html-escaped like sink_add_htmlescaped(). */
static void sink_add_url_htmlescaped(parse_sink *const sink,
                                     const char *const s) {
  if (sink_raw_text(sink)) {
    sink_add_escaped(sink, s, escape_url_for_script_text, 3);
  } else if (*sink->inscript) {
    /* handler or write string */
    sink_add_escaped(sink, s, escape_url_for_markup_in_script,
                     HTS_HTMLESCAPE_MAXEXP);
  } else {
    sink_add_escaped(sink, s, escape_url_for_attr, HTS_HTMLESCAPE_MAXEXP);
  }
}

/* Append the absolute URL of adr and fil, with the login unless privacy is on.
   An adr with no "//" gets "http://", and is written as it is if noauth_raw. */
static void sink_add_absolute_url(parse_sink *const sink, const char *const adr,
                                  const char *const fil,
                                  const hts_boolean passprivacy,
                                  const hts_boolean noauth_raw) {
  const hts_boolean has_authority = link_has_authority(adr);

  if (!has_authority) {
    sink_add(sink, "http://");
  } else {
    const char *const aut = strstr(adr, "//");

    sink_add_n(sink, hts_span_at(adr, (size_t) (aut - adr) + 2));
  }
  if (passprivacy)
    sink_add_url_htmlescaped(sink, jump_identification_const(adr));
  else if (!has_authority && noauth_raw)
    sink_add_url_htmlescaped(sink, adr);
  else
    sink_add_url_htmlescaped(sink, adr_jump_protocol(adr));
  if (fil[0] != '/')
    sink_add(sink, "/");
  sink_add_url_htmlescaped(sink, fil);
}

const char *hts_parse_escape_selftest(const hts_boolean parens,
                                      const hts_boolean url,
                                      const char *const s, hts_buf out) {
  if (!parens)
    return html_inline_safe(s, out, url);
  hts_buf_cpy(out, s);
  escape_url_parens(out);
  return out.p;
}

static char script_state_class(const INSCRIPT pos) {
  switch (pos) {
  case INSCRIPT_DEFAULT:
  case INSCRIPT_NSTATES:
    break;
  case INSCRIPT_START:
  case INSCRIPT_ANTISLASH:
    return 'c';
  case INSCRIPT_SLASH:
    return '/';
  case INSCRIPT_INQUOTE:
  case INSCRIPT_INQUOTE2:
  case INSCRIPT_ANTISLASH_IN_QUOTE:
  case INSCRIPT_ANTISLASH_IN_QUOTE2:
    return 'q';
  case INSCRIPT_SLASHSLASH:
  case INSCRIPT_COMMENT:
  case INSCRIPT_COMMENT2:
    return 'm';
  case INSCRIPT_SLASH_REGEX:
  case INSCRIPT_REGEX:
  case INSCRIPT_REGEX_CLASS:
  case INSCRIPT_ANTISLASH_IN_REGEX:
  case INSCRIPT_ANTISLASH_IN_REGEX_CLASS:
    return 'r';
  case INSCRIPT_TEMPLATE:
  case INSCRIPT_ANTISLASH_IN_TEMPLATE:
  case INSCRIPT_TEMPLATE_DOLLAR:
    return 't';
  }
  return '?';
}

const char *hts_script_states_selftest(const char *const s,
                                       const hts_script_states_mode mode,
                                       hts_buf out) {
  const int inscript = 1;
  const int incss_int = mode.incss ? 1 : 0;
  INSCRIPT pos = INSCRIPT_START;
  script_substs substs = EMPTY_TYPED_ARRAY;
  script_brackets brackets = {.open = EMPTY_TYPED_ARRAY,
                              .colon = 'o',
                              .line_start = HTS_TRUE,
                              .entities = mode.entities};
  const char *html = s;
  const char *const body = s;
  const script_automate aut = {&inscript,         &mode.css_file, &incss_int,
                               &mode.js_literals, &pos,           &substs,
                               &brackets,         &html,          &body};
  size_t i = 0;

  assertf(out.size != 0);
  for (; *html != '\0' && i + 1 < out.size; html++, i++) {
    hts_automate_lookup(&aut);
    out.p[i] = script_state_class(pos);
  }
  out.p[i] = '\0';
  TypedArrayFree(substs);
  TypedArrayFree(brackets.open);
  return out.p;
}

char *hts_parse_sink_selftest(const hts_boolean enabled, const int inscript,
                              const int inscript_tag, const int inscriptgen,
                              const char *const s) {
  parse_sink sink = {.buf = EMPTY_TYPED_ARRAY,
                     .oom = HTS_FALSE,
                     .limit = hts_parse_sink_limit(0),
                     .enabled = enabled,
                     .inscript = &inscript,
                     .inscript_tag = &inscript_tag,
                     .inscriptgen = &inscriptgen};
  char *copy;

  sink_add(&sink, s);
  sink_add(&sink, "|");
  sink_add_htmlescaped(&sink, s);
  sink_add(&sink, "|");
  sink_add_htmlescaped_full(&sink, s);
  sink_add(&sink, "|");
  sink_add_url_htmlescaped(&sink, s);
  assertf(!sink.oom);
  copy = (char *) malloct(TypedArraySize(sink.buf) + 1);
  assertf(copy != NULL);
  if (TypedArraySize(sink.buf) != 0)
    memcpy(copy, TypedArrayElts(sink.buf), TypedArraySize(sink.buf));
  copy[TypedArraySize(sink.buf)] = '\0';
  TypedArrayFree(sink.buf);
  return copy;
}

size_t hts_parse_sink_limit_selftest(const size_t limit,
                                     const hts_boolean escaped,
                                     const char *const s, const int count,
                                     const char *const tail,
                                     hts_boolean *const capped) {
  const int inscript = 0;
  parse_sink sink = {.buf = EMPTY_TYPED_ARRAY,
                     .limit = limit,
                     .enabled = HTS_TRUE,
                     .inscript = &inscript,
                     .inscript_tag = &inscript,
                     .inscriptgen = &inscript};
  size_t size;
  int i;

  for (i = 0; i < count; i++) {
    if (escaped)
      sink_add_htmlescaped_full(&sink, s);
    else
      sink_add(&sink, s);
  }
  if (tail != NULL)
    sink_add(&sink, tail);
  assertf(!sink.oom);
  *capped = sink.capped;
  size = TypedArraySize(sink.buf);
  TypedArrayFree(sink.buf);
  return size;
}

/* Default port for lien's scheme (case-insensitive), 80 if absent/unknown. A
   "//" link is https on an https origin_adr and http otherwise, as resolved. */
static int scheme_default_port(const char *lien, const char *origin_adr) {
  if (strncmp(lien, "//", 2) == 0)
    return origin_adr != NULL && hts_starts_with_ci(origin_adr, "https:") ? 443
                                                                          : 80;
  if (hts_starts_with_ci(lien, "https:"))
    return 443;
  if (hts_starts_with_ci(lien, "ftp:"))
    return 21;
  return 80;
}

/* Strip the scheme's own default port (80 http, 443 https, 21 ftp) from lien's
   authority in place; :80 on https/ftp stays as a real port (#638, #614). */
void hts_strip_default_port(hts_buf link, const char *origin_adr) {
  char *const lien = link.p;
  char *a;

  if (!link_has_authority(lien))
    return;
  a = strstr(lien, "//"); // "//" authority
  if (a)
    a += 2;
  else
    a = lien;
  a = jump_toport(a);
  if (a) { // port present
    char *b = a + 1;
    char saved;
    int port;
    hts_boolean is_default;

    while (hts_isdigit((unsigned char) *b))
      b++;
    saved = *b;
    *b = '\0';
    is_default = hts_parse_url_port(a + 1, &port) &&
                 port == scheme_default_port(lien, origin_adr);
    *b = saved;
    if (is_default) { // default port, strip it
      char BIGSTK tempo[HTS_URLMAXSIZE * 2];

      tempo[0] = '\0';
      strncatbuff(tempo, lien, a - lien);
      strcatbuff(tempo, b); // skip the whole matched :port
      hts_buf_cpy(link, tempo);
    }
  }
}

/* Main parser */
/* Say once that the -#L cap is full, and record its abort (#1419). The parse
   then finishes and keeps the page it has rewritten. */
void maxlinks_give_up(httrackp *opt, volatile int *exit_xh) {
  if (hts_load_acquire_int(exit_xh) == -1)
    return;
  hts_log_print(opt, LOG_PANIC, "Too many URLs, giving up..(>%d)",
                opt->maxlink);
  hts_log_print(opt, LOG_INFO,
                "To avoid that: use #L option for more links "
                "(example: -#L1000000)");
  opt->maxlinks_reached = HTS_TRUE;
  hts_store_release_int(exit_xh, -1);
}

/* Percent-encode the control bytes of a link in place, as a browser does
   (#982). A byte grows to three, so a link that outgrows the buffer is dropped
   (*stre->error_ set, HTS_FALSE returned) rather than clipped. */
static hts_boolean escape_link_controls(httrackp *opt,
                                        htsmoduleStructExtended *stre,
                                        hts_buf link) {
  char BIGSTK tempo[HTS_URLMAXSIZE * 2];

  if (escape_control_url(link.p, HTS_BUF(tempo)) <
      sizeof(tempo) - HTS_LINK_TAIL_ROOM) {
    hts_buf_cpy(link, tempo);
    return HTS_TRUE;
  }
  *stre->error_ = 1;
  hts_log_print(opt, LOG_DEBUG, "link rejected (control bytes do not fit) %s",
                url_nologin(opt, link.p));
  return HTS_FALSE;
}

/* Decode the escapes and entities of a link, convert its path to UTF-8 and
   re-escape its query. Sets *stre->error_ and returns HTS_TRUE when the link
   no longer fits. */
static hts_boolean decode_link_escapes(htsmoduleStruct *str,
                                       htsmoduleStructExtended *stre,
                                       hts_buf link, hts_buf catbuff) {
  httrackp *const opt = (httrackp *) str->opt;
  char *const lien = link.p;

  // NULL when UTF-8 conversion is off (-%T0)
  hts_boolean declared;
  const char *const charset = page_charset(str, &declared);
  const int hasCharset = charset != NULL;
  char BIGSTK query[HTS_URLMAXSIZE * 2];
  hts_boolean too_long = HTS_FALSE;

  // cut query string
  {
    char *const a = strchr(lien, '?');
    if (a != NULL) {
      strcpybuff(query, a);
      *a = '\0';
    } else {
      query[0] = '\0';
    }
  }

  // Unescape %XX, but not yet high-chars (supposedly encoded with UTF-8)
  hts_buf_cpy(link,
              unescape_http_unharm(catbuff.p, catbuff.size, lien,
                                   1 | 2)); /* note: '%' is still escaped */

  if (!escape_link_controls(opt, stre, link))
    too_long = HTS_TRUE;

  // charset conversion for the URI filename (not the query
  // string), unless the bytes already are valid UTF-8:
  // converting those would double-encode them (#180)
  if (hasCharset && !hts_isCharsetUTF8(charset) &&
      !hts_isStringUTF8(hts_span_of(lien))) {
    char *s = hts_convertStringToUTF8(lien, strlen(lien), charset);
    if (s != NULL) {
      hts_log_print(opt, LOG_DEBUG,
                    "engine: save-name: '%s' charset "
                    "conversion from '%s' to '%s'",
                    charset, url_nologin(opt, lien), url_nologin(opt, s));
      /* One byte can become three, and a clipped URL names
         another resource, so drop the link instead. */
      if (strlen(s) < link.size - HTS_LINK_TAIL_ROOM) {
        hts_buf_cpy(link, s);
      } else {
        *stre->error_ = 1;
        too_long = HTS_TRUE;
        hts_log_print(opt, LOG_WARNING,
                      "Link is too long after charset conversion: %s",
                      url_nologin(opt, lien));
      }
      freet(s);
    }
  }

  // decode URI entities with UTF-8 charset
  if (hts_unescapeEntities(lien, link) != 0) {
    hts_log_print(opt, LOG_WARNING, "could not decode URI '%s' as UTF-8",
                  url_nologin(opt, lien));
  }

  // decode query entities with the page charset, out-of-place
  // because the escape grows it (#854)
  if (hasCharset) {
    char BIGSTK decoded[sizeof(query)];

    if (hts_unescapeEntitiesWithCharsetSpecial(query, HTS_BUF(decoded), charset,
                                               UNESCAPE_ENTITIES_URL_QUERY) ==
        0) {
      strcpybuff(query, decoded);
    } else {
      hts_log_print(opt, LOG_WARNING,
                    "could not decode query string '%s' with "
                    "charset '%s'",
                    query, charset);
    }
  }

  // Decode remaining %XX high characters with UTF-8
  // but only when this leads to valid UTF-8.
  // Otherwise, leave them unescaped.
  if (hts_unescapeUrlSpecial(lien, catbuff, UNESCAPE_URL_NO_ASCII) == 0) {
    hts_buf_cpy(link, catbuff.p);
  } else {
    hts_log_print(opt, LOG_WARNING, "could not URL-decode string '%s'",
                  url_nologin(opt, lien));
  }

  // an entity or the charset conversion can yield a raw CR or LF, which would
  // split every line-based record of the URL (cache headers, logs, WARC)
  if (!escape_link_controls(opt, stre, link))
    too_long = HTS_TRUE;

  // we need to encode query string non-ascii chars,
  // leaving the encoding as-is (unlike the file part)
  // and copy back query
  {
    const size_t cap = link.size - HTS_LINK_TAIL_ROOM;
    const size_t used = strlen(lien);

    // the append grows the query too, and clips silently on
    // overflow: drop, or we fetch a query nobody wrote (#982)
    if (used >= cap ||
        append_escape_check_url(query, hts_buf_at(lien, cap)) >= cap - used) {
      *stre->error_ = 1;
      too_long = HTS_TRUE;
      hts_log_print(opt, LOG_DEBUG, "link rejected (query does not fit) %s",
                    url_nologin(opt, lien));
    }
  }
  return too_long;
}

/* Store a base or codebase link, or prefix another link with the base that
   applies. Returns HTS_TRUE when it drops the link for its length. */
static hts_boolean resolve_link_base(htsmoduleStruct *str,
                                     htsmoduleStructExtended *stre,
                                     hts_buf link, hts_link_role p_type,
                                     hts_boolean p_xmlbase) {
  httrackp *const opt = (httrackp *) str->opt;
  const int ptr = *str->ptr_;
  htsblk *const r = stre->r_;
  char *const codebase = stre->codebase;
  char *const base = stre->base;
  char *const lien = link.p;
  hts_boolean too_long = HTS_FALSE;

  hts_log_print(opt, LOG_DEBUG, "position link check %s",
                url_nologin(opt, lien));

  if (link_role_is_base(p_type)) {
    // a codebase names a directory
    if (p_type == HTS_LINK_CODEBASE) {
      if (strnotempty(lien)) {
        if (hts_lastchar(lien) != '/') {
          hts_buf_cat(link, "/");
        }
      }
    }

    /* A base with no authority is relative per RFC 3986 5.2,
       except the hostname shape legacy markup writes. */
    if (p_type == HTS_LINK_BASE && !link_has_authority(lien) &&
        link_base_is_hostname(lien)) {
      char BIGSTK tmp[HTS_URLMAXSIZE * 2];

      strcpybuff(tmp, "http://");
      strcatbuff(tmp, lien);
      hts_buf_cpy(link, tmp);
    }

    /* only one ending / (bug on some pages) */
    if (strlen(lien) > 2) {
      size_t len = strlen(lien);

      while (len > 1 && lien[len - 1] == '/' &&
             lien[len - 2] == '/') /* double // (bug) */
        lien[--len] = '\0';
    }
    // resolve a relative base against the page
    if (!link_has_authority(lien)) {
      lien_adrfil af2;

      if (ident_url_relatif(lien, heap_adr(opt, ptr), heap_fil(opt, ptr),
                            &af2) < 0) {
        *stre->error_ = 1;
      } else if (strlen(af2.adr) + strlen(af2.fil) >=
                 link.size - HTS_LINK_TAIL_ROOM - sizeof("http:///")) {
        /* The rebuild below is unbounded in the two of them. This sets no
           too_long, because a base is never reported. */
        *stre->error_ = 1;
        hts_log_print(opt, LOG_WARNING, "Link is too long once resolved: %s",
                      url_nologin(opt, lien));
      } else {
        // an https page's address already names its scheme
        hts_buf_cpy(link, link_has_authority(af2.adr) ? "" : "http://");
        hts_buf_cat(link, af2.adr);
        if (*af2.fil != '/')
          hts_buf_cat(link, "/");
        hts_buf_cat(link, af2.fil);
        {
          char *a;

          a = hts_lastcharptr(lien);
          while ((*a) && (*a != '/') && (a > lien))
            a--;
          if (*a == '/') {
            *(a + 1) = '\0';
          }
        }
      }
    }

    if (!*stre->error_) {
      if (p_type == HTS_LINK_BASE) {
        char *a = hts_lastcharptr(lien);
        char *start_of_filename = jump_identification(lien);

        if (start_of_filename != NULL &&
            (start_of_filename = strchr(start_of_filename, '/')) != NULL)
          start_of_filename++;
        if (start_of_filename == NULL)
          hts_buf_cat(link, "/");
        while ((a > lien) && (*a) && (*a != '/'))
          a--;
        if (*a == '/') {
          if (start_of_filename != NULL && a + 1 >= start_of_filename) {
            *(a + 1) = '\0'; // keep the directory
          }
        } else {
          *lien = '\0';
          *stre->error_ = 1;
        }
      }
      // remember the base or the codebase
      if (p_type == HTS_LINK_BASE) {
        // browsers ignore xml:base in HTML
        if (!p_xmlbase || !is_html_mime_type(r->contenttype))
          strlcpybuff(base, lien, HTS_URLMAXSIZE * 2);
      } else {
        strlcpybuff(codebase, lien, HTS_URLMAXSIZE * 2);
      }

      hts_log_print(opt, LOG_DEBUG, "code/codebase link %s base %s",
                    url_nologin(opt, lien), url_nologin(opt, base));
    }

  } else {
    char *_base;

    if (p_type == HTS_LINK_APPLET_CODE)
      _base = codebase;
    else
      _base = base;

    // prefix the base href
    if (strnotempty(_base)) {
      if (!link_has_authority(lien)) {
        if (*lien != '/') { // relative to the directory
          if ((strlen(_base) + strlen(lien)) < HTS_URLMAXSIZE) {
            lien_adrfil af;

            // mailto: and co: do NOT add base
            if (ident_url_relatif(lien, heap_adr(opt, ptr), heap_fil(opt, ptr),
                                  &af) >= 0) {
              char BIGSTK tempo[HTS_URLMAXSIZE * 2];

              strcpybuff(tempo, _base);
              strcatbuff(tempo, lien + ((*lien == '/') ? 1 : 0));
              hts_buf_cpy(link, tempo);

              hts_log_print(opt, LOG_DEBUG,
                            "link modified with code/codebase %s",
                            url_nologin(opt, lien));
            }
          } else {
            *stre->error_ = 1;
            too_long = HTS_TRUE;
            hts_log_print(opt, LOG_ERROR, "Link %s too long with base href",
                          url_nologin(opt, lien));
          }
        } else {
          lien_adrfil baseaf;
          if (ident_url_absolute(_base, &baseaf) >= 0) {
            if ((strlen(baseaf.adr) + strlen(lien)) < HTS_URLMAXSIZE) {
              char BIGSTK tempo[HTS_URLMAXSIZE * 2];

              tempo[0] = '\0';
              if (!link_has_authority(baseaf.adr)) {
                strcatbuff(tempo, "http://");
              }
              strcatbuff(tempo, baseaf.adr);
              strcatbuff(tempo, lien);
              hts_buf_cpy(link, tempo);

              hts_log_print(opt, LOG_DEBUG,
                            "link modified with code/codebase %s",
                            url_nologin(opt, lien));
            } else {
              *stre->error_ = 1;
              too_long = HTS_TRUE;
              hts_log_print(opt, LOG_ERROR, "Link %s too long with base href",
                            url_nologin(opt, lien));
            }
          }
        }
      }
    }
  }
  return too_long;
}

/* Does the HTTP charset, or else the page's meta, declare ISO-2022-JP? A UTF-8
   byte order mark overrides both. */
static hts_boolean page_is_iso2022jp(const htsblk *const r) {
  static const char *const labels[] = {"iso-2022-jp", "csiso2022jp", NULL};

  if (r->size >= 3 && memcmp(r->adr, "\xEF\xBB\xBF", 3) == 0)
    return HTS_FALSE;

  char *meta = r->charset[0] == '\0' && is_html_mime_type(r->contenttype)
                   ? hts_getCharsetFromMetaPrescan(hts_blk_body(r))
                   : NULL;
  const char *const charset = meta != NULL ? meta : r->charset;
  static const char *const blank = " \t\n\f\r";
  const hts_span label = hts_span_trim(hts_span_of(charset), blank, blank);
  const hts_boolean declared =
      hts_span_index_ci(label, labels) >= 0 ? HTS_TRUE : HTS_FALSE;

  freet(meta);
  return declared;
}

/* Mask ISO-2022-JP character bytes so no scan reads them as markup. Return the
   served copy, or NULL if nothing was masked. */
static char *iso2022jp_hide_text(htsblk *const r, hts_boolean *const oom) {
  const char *const end = r->adr + r->size;
  hts_boolean text = HTS_FALSE;
  char *served = NULL;
  char *s;

  *oom = HTS_FALSE;
  if (memchr(r->adr, '\x1b', (size_t) r->size) == NULL || !page_is_iso2022jp(r))
    return NULL;
  for (s = r->adr; s < end; s++) {
    // a browser ignores any other escape sequence
    if (s[0] == '\x1b' && end - s >= 3 &&
        ((s[1] == '(' && (s[2] == 'B' || s[2] == 'J' || s[2] == 'I')) ||
         (s[1] == '$' && (s[2] == '@' || s[2] == 'B')))) {
      text = s[1] == '$' || s[2] == 'I' ? HTS_TRUE : HTS_FALSE;
      s += 2;
    } else if (text) {
      if (served == NULL) {
        served = malloct((size_t) r->size + 1);
        if (served == NULL) {
          *oom = HTS_TRUE;
          return NULL;
        }
        memcpy(served, r->adr, (size_t) r->size + 1);
      }
      *s = 'x';
    }
  }
  return served;
}

/* Put back the bytes that iso2022jp_hide_text() replaced in the page. */
static void iso2022jp_show_text(htsblk *const r, char **const served) {
  if (*served != NULL) {
    memcpy(r->adr, *served, (size_t) r->size);
    freet(*served);
  }
}

/* P points into the page: return it, or its twin in SERVED if there is one. */
static const char *served_at(const char *const served, const htsblk *const r,
                             const char *const p) {
  return served != NULL ? served + (p - r->adr) : p;
}

/* Write the index.html entry of the page, under its title if it has one. */
static void makeindex_add_entry(htsmoduleStruct *str,
                                htsmoduleStructExtended *stre, const char *html,
                                const hts_boolean has_title,
                                int *detect_title) {
  httrackp *const opt = (httrackp *) str->opt;
  const int ptr = *str->ptr_;
  const char *const template_header = stre->template_header_;
  const char *const template_body = stre->template_body_;
  char *const makeindex_firstlink = stre->makeindex_firstlink_;

  if (*stre->makeindex_fp_ == NULL) {
    file_notify(opt, "", "",
                hts_optpath(opt, StringBuff(opt->path_html_utf8), "index.html"),
                1, 1, 0);
    verif_backblue(opt, StringBuff(opt->path_html_utf8));
    *stre->makeindex_fp_ = filecreate(
        &opt->state.strc,
        hts_optpath(opt, StringBuff(opt->path_html_utf8), "index.html"));
    if (*stre->makeindex_fp_ != NULL) {

      // Header
      hts_template_format(*stre->makeindex_fp_, template_header,
                          "<!-- Mirror and index made by HTTrack Website "
                          "Copier/" HTTRACK_VERSION " " HTTRACK_AFF_AUTHORS
                          " -->",
                          /* EOF */ NULL);

    } else
      *stre->makeindex_done_ = -1; // failed, give up
  }

  if (*stre->makeindex_fp_ != NULL) {
    char BIGSTK tempo[HTS_URLMAXSIZE * 2];
    char BIGSTK s[HTS_URLMAXSIZE * 2];
    char *a = NULL;
    char *b = NULL;

    s[0] = '\0';
    if (has_title) {
      a = strchr(html, '>');
      if (a != NULL) {
        a++;
        while (is_space(*a))
          a++;
        b = strchr(a, '<'); // next tag
      }
    }
    const hts_buf index_path = OPT_GET_HTS_BUF(opt);

    /* the output path is capped well under the buffer */
    assertf(hts_path_join(index_path, StringBuff(opt->path_html_utf8),
                          "index.html"));
    if (lienrelatif(HTS_BUF(tempo), heap_at(opt, ptr)->sav, index_path.p) ==
        0) {
      *detect_title = 1; // indexed for this page
      (*stre->makeindex_links_)++;
      strlcpybuff(makeindex_firstlink, tempo, HTS_URLMAXSIZE * 2);
      /* MHTML: the first link is the primary part */
      if (opt->mimehtml) {
        strlcpybuff(makeindex_firstlink, "cid:primary/primary",
                    HTS_URLMAXSIZE * 2);
      }

      if ((b == a) || (a == NULL) || (b == NULL)) { // no title
        strcpybuff(s, tempo);
      } else if ((b - a) < 256) {
        b--;
        while (is_space(*b))
          b--;
        (void) !hts_buf_put_span(
            HTS_BUF(s), hts_span_at(a, b - a + 1)); // b - a is under 256
      }

      // Decode title with encoding
      {
        hts_boolean declared;
        const char *const charset = page_charset(str, &declared);

        // Guessed charset: never re-encode valid UTF-8 (#833)
        if (charset != NULL && !hts_isCharsetUTF8(charset) &&
            (declared || !hts_isStringUTF8(hts_span_of(s)))) {
          char *sUtf = hts_convertStringToUTF8(s, strlen(s), charset);

          if (sUtf != NULL) {
            /* UTF-8 can expand past s[]; truncate to fit */
            snprintf(s, sizeof(s), "%s", sUtf);
            freet(sUtf);
            /* a charset can decode another byte to '<' (EBCDIC 0x4C) */
            s[strcspn(s, "<")] = '\0';
          }
        }
      }

      // Body
      inplace_escape_uri_utf(HTS_SIZED(tempo));
      hts_template_format(*stre->makeindex_fp_, template_body, tempo, s,
                          /* EOF */ NULL);
    }
  }
}

/* Add a first-level page to the top index.html, and close the index once a
   deeper page comes. */
static void makeindex_add_page(htsmoduleStruct *str,
                               htsmoduleStructExtended *stre, const char *html,
                               const char *served, int *detect_title,
                               const char *in_media) {
  httrackp *const opt = (httrackp *) str->opt;
  const int ptr = *str->ptr_;
  htsblk *const r = stre->r_;
  const char *const template_footer = stre->template_footer_;
  char *const makeindex_firstlink = stre->makeindex_firstlink_;
  int p = 0; // > 0: a title tag at html, -1: index the page with no title

  if (opt->depth ==
      heap_at(opt, ptr)->depth) { // always index the first-level pages
    if (!in_media) {
      if (opt->makeindex && (ptr > 0)) {
        if (opt->getmode & HTS_GETMODE_HTML) {
          p = hts_starts_with_ci(html, "title");
          if (p) {
            if (html_prevc(html, r->adr) == '/')
              p = 0; // </title>
          } else {
            if (hts_starts_with_ci(html, "/html"))
              p = -1;
            else if (hts_starts_with_ci(html, "body"))
              p = -1;
            else if (html - r->adr >= r->size - 1)
              p = -1;
            else if (html - r->adr >= r->size - 2) // we got to hurry
              p = -1;
          }
        } else
          p = 0;

        // the served title stops at its first '<', so none reaches the index
        if (p)
          makeindex_add_entry(str, stre, served_at(served, r, html), p > 0,
                              detect_title);
      }
    }

  } else if (heap_at(opt, ptr)->depth <
             opt->depth) { // deeper page: close the index
    hts_finish_makeindex(opt, stre->makeindex_done_, stre->makeindex_fp_,
                         *stre->makeindex_links_, makeindex_firstlink,
                         template_footer, "primary", "primary");
  }
}

/* htsparse()'s state that lives across iterations of its byte loop. */
typedef struct parse_state {
  const char *html;      /* parse cursor */
  const char *lastsaved; /* one past the last byte copied to the sink */
  char *served; /* the page as served while its text is hidden, else NULL */

  struct {                       /* the tag being scanned */
    int intag;                   /* inside a tag */
    const char *intag_start;     /* the '<' of the current tag */
    const char *intag_name;      /* the current tag's name */
    hts_tag_kind kind;           /* HTS_TAG_START or HTS_TAG_END */
    hts_span name;               /* its name, past blanks when lax */
    hts_boolean lax;             /* the reader reads no tag at this '<' */
    /* A '<' inside an open tag keeps the old attribute walk and name rule
       until the tag reader ends tags, and every nested branch goes then. */
    hts_boolean nested;
    hts_span nested_name;        /* if nested, the name by the old rule */
    const char *attr_scan;       /* how far the old walk has read */
    hts_span attr_rest;          /* what at_tag_attr() has not read yet */
    const char *attr_at;         /* where the last attribute read starts */
    const char *intag_startattr; /* start of the current attribute */
    int intag_start_valid;       /* intag_start points at a real tag */
    const char *meta_refresh_at; /* the content= of a <meta> refresh */
    const char *meta_refresh_end; /* the end of its value */
    const char *meta_read_end;    /* where the last whole <meta> read ended */
    hts_span meta_tag;            /* the last <meta> read whole */
    hts_span meta_rest;           /* its attributes after meta_next */
    const char *meta_next;        /* its next attribute name, or NULL */
    const char *quoted_value_end; /* Where does the quoted value close? */
  } tag;

  struct {                        /* script, style and comment state */
    int incomment;                /* inside <!-- */
    const char *comment_close;    /* cached end of comment at or after html */
    hts_boolean comment_unclosed; /* no end of comment left in the page */
    int inscript;                 /* inside a script or style body */
    int incss;                    /* CSS lets url(x) go unquoted */
    int inscript_locked; /* a .js or .css file: </script> does not exit */
    INSCRIPT inscript_state_pos; /* automaton state */
    script_substs substs;        /* the ${...} still open */
    script_brackets brackets;    /* the ( { and ? still open */
    hts_boolean js_literals;     /* is the body JavaScript? */
    const char *body;            /* where the script body begins */
    const char *inscript_name;   /* the tag that opened the script */
    const char
        *body_end; /* '<' ending the last body, page end, or page start */
    int inscript_tag;        /* inside an event handler such as onLoad="..." */
    char inscript_tag_lastc; /* the quote that ends that handler */
    const char *handler_value_end; /* Where does that value end, if known? */
    int inscriptgen;         /* inside generated HTML, as in obj.write("...") */
    const char *scriptgen_end; /* the closing quote of that string */
    hts_boolean css_file;    /* the whole document is a stylesheet */
  } script;

  struct {                /* facts about the whole page */
    const char *in_media; /* media link list kind ("LNK", "AAM"), or NULL */
    int nofollow;         /* stop scanning links */
    int parent_relative;  /* links resolve against the parent (.js) */
    int link_frame;       /* what a link with no target navigates, once known */
    hts_fetch_tag fetch_tag;        /* the tag a fetched link came from */
    int detect_title;               /* this page entered the index */
    int emited_footer;              /* footer comment tags emitted */
    hts_boolean bare_html_end;      /* </html> seen before any footer */
    const char *rcdata_close;       /* end of the <title> or <textarea> */
    hts_boolean rcdata_unclosed[2]; /* a <title>, <textarea> found no end */
    int parseall_lastc;             /* last byte seen by the parseall scan */
    hts_boolean sf_may_mark;        /* --single-file: mark this one? */
    time_t user_interact_timestamp; /* last user-interaction poll */
    int back_add_stats;       /* opt->state.back_add_stats at the last check */
    unsigned int stats_calls; /* engine_stats_tick() counter */
    hts_boolean warned_too_long; /* "Link is too long" already warned */
    hts_boolean warned_relative; /* "Error building relative" already warned */
  } page;

  parse_sink sink; /* output HTML */
} parse_state;

/* Put the script automaton back in code, outside any ${...}, for a body that
   begins at "body" or later. */
static void script_state_reset(parse_state *const ps, const char *body) {
  ps->script.inscript_state_pos = INSCRIPT_START;
  TypedArraySize(ps->script.substs) = 0;
  TypedArraySize(ps->script.brackets.open) = 0;
  ps->script.brackets.closed = '\0';
  ps->script.brackets.colon = 'o';
  ps->script.brackets.last = NULL;
  ps->script.brackets.before_word = NULL;
  ps->script.brackets.scanned = NULL;
  ps->script.brackets.line_start = HTS_TRUE;
  ps->script.brackets.html_comment = HTS_FALSE;
  ps->script.brackets.division = HTS_FALSE;
  ps->script.brackets.entities = HTS_FALSE;
  ps->script.body = body;
  ps->script.js_literals = HTS_TRUE;
}

/* What htsparse() knows about the link at the cursor, reset for each byte. */
typedef struct parse_link {
  int p;       /* offset from html to a link value, 0 none, -1 stop looking */
  int valid_p; /* take the link even when p is 0 */
  int module_base;           /* module specifier: resolve against the script */
  int ending_p;              /* the quote that ends the value, or 0 */
  hts_boolean escape_parens; /* is this a CSS url()? */
  char entity_end;           /* quote of an entity-quoted url() */
  int archivetag_p;          /* archive=: comma-separated archives */
  int srcset_p;              /* srcset="url1 480w, url2 2x": list of URLs */
  int dataattr_p;            /* data-src / data-srcset: may hold a template */
  int unquoted_script;       /* an unquoted script link: quotes do not end it */
  hts_link_role p_type;      /* what the link is for */
  hts_boolean p_xmlbase;     /* the base came from xml:base= */
  int p_nocatch;             /* write the link but do not fetch it */
  int p_searchMETAURL;       /* look for ..URL=<url> */
  char meta_quote;           /* the quote after URL=, which ends the URL */
  int add_class;             /* add .class if missing */
} parse_link;

/* Emit the --footer, plus the charset meta when emited_footer is 1, so the
   caller counts the emission first. PTR is the page's heap index. */
static void parse_emit_footer(parse_state *const ps, const httrackp *const opt,
                              const htsblk *const r, const int ptr) {
  const char *eol = "\n";

  if (strchr(r->adr, '\r'))
    eol = "\r\n";
  if (StringNotEmpty(opt->footer) ||
      opt->urlmode != HTS_URLMODE_KEEP_ORIGINAL) {
    if (StringNotEmpty(opt->footer)) {
      char BIGSTK tempo[1024 + HTS_URLMAXSIZE * 2];
      char gmttime[256];
      char BIGSTK safe_adr[HTS_URLMAXSIZE * 3 + 4];
      char BIGSTK plain_fil[HTS_URLMAXSIZE * 2];
      char BIGSTK safe_fil[HTS_URLMAXSIZE * 3 + 4];
      char BIGSTK safe_url[HTS_URLMAXSIZE * 6 + 16];
      char safe_lastmod[sizeof(r->lastmodified) * 3 + 4];
      char safe_ctype[sizeof(r->contenttype) * 3 + 4];
      char safe_charset[sizeof(r->charset) * 3 + 4];
      char status_str[16];
      char size_str[32];
      // {url} scheme: jump_identification_const strips it for
      // http/https/ftp, so re-add it (http for a bare host).
      const char *const url_host =
          jump_identification_const(heap_adr(opt, ptr));
      const char *const url_scheme =
          strstr(url_host, "://") != NULL                      ? ""
          : hts_starts_with_ci(heap_adr(opt, ptr), "https://") ? "https://"
          : hts_starts_with_ci(heap_adr(opt, ptr), "ftp://")   ? "ftp://"
                                                               : "http://";

      // credentials are already stripped and the scheme is a literal, so no
      // re-escaping
      html_inline_safe(url_host, HTS_BUF(safe_adr), HTS_TRUE);
      // a posted form, a password perhaps, stays out of the saved page
      if (!hts_buf_put_span(HTS_BUF(plain_fil),
                            fil_without_post(heap_fil(opt, ptr))))
        plain_fil[0] = '\0';
      html_inline_safe(plain_fil, HTS_BUF(safe_fil), HTS_TRUE);
      snprintf(safe_url, sizeof(safe_url), "%s%s%s", url_scheme, safe_adr,
               safe_fil);
      snprintf(status_str, sizeof(status_str), "%d", r->statuscode);
      snprintf(size_str, sizeof(size_str), LLintP, (LLint) r->size);
      time_gmt_rfc822(HTS_BUF(gmttime));

      {
        // Network strings go through html_inline_safe(), because a
        // "-->" would close the footer's HTML comment (#165).
        const char *values[HTS_FOOTER_FIELD_COUNT] = {NULL};

        values[HTS_FOOTER_ADDR] = safe_adr;
        values[HTS_FOOTER_PATH] = safe_fil;
        values[HTS_FOOTER_URL] = safe_url;
        values[HTS_FOOTER_DATE] = gmttime;
        values[HTS_FOOTER_LASTMODIFIED] =
            html_inline_safe(r->lastmodified, HTS_BUF(safe_lastmod), HTS_FALSE);
        values[HTS_FOOTER_VERSION] = HTTRACK_VERSIONID;
        values[HTS_FOOTER_MIME] =
            html_inline_safe(r->contenttype, HTS_BUF(safe_ctype), HTS_FALSE);
        values[HTS_FOOTER_CHARSET] =
            html_inline_safe(r->charset, HTS_BUF(safe_charset), HTS_FALSE);
        values[HTS_FOOTER_STATUS] = status_str;
        values[HTS_FOOTER_SIZE] = size_str;

        tempo[0] = '\0';
        strcatbuff(tempo, eol);
        // Overflow (<0) leaves tempo unterminated, and the closing
        // eol is reserved below because strcatbuff aborts rather
        // than clips: either one would kill the crawl.
        if (hts_footer_format(
                hts_buf_skip(hts_buf_at(tempo, sizeof(tempo) - strlen(eol)),
                             strlen(tempo)),
                StringBuff(opt->footer), values) >= 0) {
          strcatbuff(tempo, eol);
          sink_add(&ps->sink, tempo);
        }
      }
    }
    // the charset meta goes with the first emission only
    if (ps->page.emited_footer == 1 && strnotempty(r->charset)) {
      sink_add(&ps->sink,
               "<!-- Added by HTTrack --><meta http-equiv=\"content-type\" "
               "content=\"text/html;charset=");
      sink_add(&ps->sink, r->charset);
      sink_add(&ps->sink, "\" /><!-- /Added by HTTrack -->");
      sink_add(&ps->sink, eol);
    }
  }
}

/* Does the QUOTE at E close the value opened just before S? It must be
   followed by a space, '>' or the end, and not be the opening quote of
   a later attribute, which an unclosed quote on a sloppy page would reach. */
static hts_boolean quote_closes_value(const char *const s, const char *const e,
                                      const char *const end) {
  const char *p = e;

  if (e + 1 < end && !is_realspace(e[1]) && e[1] != '>')
    return HTS_FALSE;
  while (p > s && is_realspace(p[-1]))
    p--;
  return p[-1] != '=';
}

/* Does a name and '=' follow the space or quote at I in V? */
static hts_boolean starts_attribute(const hts_span v, const size_t i) {
  size_t j = i + 1;

  while (j < v.len && !is_space(v.p[j]) && v.p[j] != '=')
    j++;
  if (j == i + 1)
    return HTS_FALSE;
  while (j < v.len && is_realspace(v.p[j]))
    j++;
  return j < v.len && v.p[j] == '=';
}

/* Does the '<' at I in V open a tag, as "<b", "</", "<!" or "< a href=" do?
   In CODE, any '<' not followed by a space does, as on master. */
static hts_boolean opens_tag(const hts_span v, const size_t i,
                             const hts_boolean code) {
  size_t j = i + 1;

  if (code && !is_realspace(v.p[j]))
    return HTS_TRUE;
  if (v.p[j] == '/' || v.p[j] == '!' || hts_isalpha((unsigned char) v.p[j]))
    return HTS_TRUE;
  // the tag scan skips spaces after '<', but "a < b" in a script is no tag
  while (j < v.len && is_realspace(v.p[j]))
    j++;
  if (j >= v.len || !hts_isalpha((unsigned char) v.p[j]))
    return HTS_FALSE;
  while (j < v.len && hts_isalnum((unsigned char) v.p[j]))
    j++;
  if (j < v.len && v.p[j] == '>')
    return HTS_TRUE;
  if (j >= v.len || !is_space(v.p[j]))
    return HTS_FALSE;
  while (j + 1 < v.len && is_realspace(v.p[j + 1]))
    j++;
  return starts_attribute(v, j);
}

/* Does V hold a tag, or in plain text (not CODE) a name and '=' after a space
   or quote? Then the quote that seems to close V is a stray one. */
static hts_boolean value_holds_markup(const hts_span v,
                                      const hts_boolean code) {
  size_t i;

  for (i = 0; i + 1 < v.len; i++) {
    if (v.p[i] == '<' && opens_tag(v, i, code))
      return HTS_TRUE;
    if (!code && is_space(v.p[i]) && starts_attribute(v, i))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Return the closing QUOTE of a value starting at S, or NULL when none looks
   like one, so '>' ends the tag as it always did. An unquoted value ('\0')
   ends at the first space or '>', or at the end of the page. CODE marks a
   script, where "x = 1" is no attribute. */
static const char *attr_value_end(const char *const s, const char quote,
                                  const hts_boolean code,
                                  const htsblk *const r) {
  const char *const end = r->adr + r->size;
  const char *e;

  if (quote == '\0') {
    for (e = s; e < end && !is_realspace(*e) && *e != '>'; e++)
      ;
    return e;
  }
  e = memchr(s, quote, (size_t) (end - s));
  return e != NULL && quote_closes_value(s, e, end) &&
                 !value_holds_markup(hts_span_between(s, e), code)
             ? e
             : NULL;
}

/* Return where a handler value starting at S ends, QUOTE being the one that
   opened it or '\0' for none. Return NULL for any other QUOTE (a newline), or
   when the value does not look closed, so the old rule applies. */
static const char *handler_end_at(const char *const s, const char quote,
                                  const htsblk *const r) {
  return quote == '"' || quote == '\'' || quote == '\0'
             ? attr_value_end(s, quote, HTS_TRUE, r)
             : NULL;
}

/* Can the automaton read the handler value [from, end) as JavaScript? Not when
   an entity such as &quot; quotes a string it holds, or its end is unknown. */
static hts_boolean handler_is_plain_js(const char *from, const char *end) {
  if (end == NULL)
    return HTS_FALSE;
  for (; from < end; from++) {
    if (*from == '&' && html_entity_quote(from, NULL) != '\0')
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Is the cursor inside a quoted attribute value, where '<' and '>' are text? */
static hts_boolean in_quoted_value(const parse_state *const ps) {
  return ps->tag.quoted_value_end != NULL &&
         ps->html < ps->tag.quoted_value_end;
}

/* Does the quote at the cursor open a value, being the first byte after '='? */
static hts_boolean quote_opens_value(const parse_state *const ps) {
  const char *p = ps->html - 1;

  while (p > ps->tag.intag_start && is_realspace(*p))
    p--;
  return p > ps->tag.intag_start && *p == '=';
}

/* Walk the open tag's attributes up to the cursor. Returns the cursor when an
   attribute starts there, a later byte when the cursor is inside the one
   before, or an earlier byte when none is left. */
static const char *tag_attr_walk(parse_state *const ps) {
  hts_tag_attr at;

  while (ps->tag.attr_at < ps->html &&
         hts_tag_attr_next(&ps->tag.attr_rest, &at))
    ps->tag.attr_at = at.name.p;
  return ps->tag.attr_at;
}

/* Does a real attribute start at the cursor, not a word in a quoted value?
   Each call resumes the walk where the last one ended. */
static hts_boolean at_tag_attr(parse_state *const ps, const htsblk *const r) {
  if (ps->tag.nested) { // the old walk
    const char *s = ps->tag.attr_scan;

    while (s < ps->html && *s != '>')
      s = tag_attr_next(s, r->adr + r->size);
    ps->tag.attr_scan = s;
    return s == ps->html;
  }
  return tag_attr_walk(ps) == ps->html;
}

/* Is the open tag a start tag called name? It accepts the lax read of
   "< style>", which tag_read_is() refuses. */
static hts_boolean tag_name_is(const parse_state *const ps,
                               const char *const name) {
  if (ps->tag.nested) // the old name rule
    return hts_span_eq_ci(ps->tag.nested_name, hts_span_of(name));
  return ps->tag.kind == HTS_TAG_START &&
         hts_span_eq_ci(ps->tag.name, hts_span_of(name));
}

/* Is the open tag of this kind and name, and not a lax read? */
static hts_boolean tag_read_is(const parse_state *const ps,
                               const hts_tag_kind kind,
                               const char *const name) {
  return !ps->tag.lax && ps->tag.kind == kind &&
         hts_span_eq_ci(ps->tag.name, hts_span_of(name));
}

/* Is the cursor inside an event handler whose known end is still ahead? */
static hts_boolean handler_holds_gt(const parse_state *const ps) {
  // inscript_tag drops an end left by a handler that closed another way
  return ps->script.inscript_tag && ps->script.handler_value_end != NULL &&
         ps->html < ps->script.handler_value_end;
}

/* Is the cursor at or past the end of the event handler it is in? */
static hts_boolean handler_ends_here(const parse_state *const ps) {
  if (ps->script.handler_value_end != NULL)
    return ps->html >= ps->script.handler_value_end;
  return ps->script.inscript_tag_lastc != '\0' &&
         *ps->html == ps->script.inscript_tag_lastc;
}

/* Is ps->html inside <title> or <textarea>? Updates ps->page.rcdata_close. */
static hts_boolean in_rcdata_element(parse_state *const ps,
                                     const hts_boolean in_tag,
                                     const htsblk *const r) {
  static const char *const tags[] = {"title", "textarea"};
  size_t i;

  if (ps->page.rcdata_close != NULL) {
    if (ps->html < ps->page.rcdata_close)
      return HTS_TRUE;
    ps->page.rcdata_close = NULL;
  }
  if (in_tag) // a '<' in an attribute value
    return HTS_FALSE;
  for (i = 0; i < sizeof(tags) / sizeof(tags[0]); i++) {
    if (tag_read_is(ps, HTS_TAG_START, tags[i]) &&
        !ps->page.rcdata_unclosed[i]) {
      const char *const gt = strchr(ps->html, '>');
      hts_span body;
      size_t close;

      if (gt == NULL || gt[-1] == '/') // <title /> holds no text
        return HTS_FALSE;
      // by position, so a comment or CDATA inside cannot hide the end
      body = hts_span_between(gt + 1, r->adr + r->size);
      close = hts_tag_body_end(body, tags[i]);
      ps->page.rcdata_close = close < body.len ? body.p + close : NULL;
      // no later one can find an end either
      ps->page.rcdata_unclosed[i] = ps->page.rcdata_close == NULL;
      return ps->page.rcdata_close != NULL;
    }
  }
  return HTS_FALSE;
}

/* Bytes the reader needs to tell a start "<a" or end "</a" from other '<'. */
#define TAG_KIND_WINDOW 3

/* Longest name read, to keep a run of '<' linear. */
#define TAG_NAME_MAX 256

/* Where does the tag name starting at s end? Where the tag reader ends it, or
   TAG_NAME_MAX bytes on. */
static const char *tag_name_end(const char *s, const char *const end) {
  const char *const stop = s + hts_min_size(TAG_NAME_MAX, (size_t) (end - s));

  while (s < stop && *s != '/' && *s != '>' &&
         (*s == '\v' || !is_realspace(*s)))
    s++;
  return s;
}

/* Read the kind and name of the tag at ps->html, and restart its attribute
   walk. The reader sees only the first bytes, because a whole read at each
   '<' would be quadratic. */
static void tag_name_read(parse_state *const ps, const htsblk *const r) {
  const char *const lt = ps->html;
  const char *const end = r->adr + r->size;
  hts_tag_page page = hts_tag_page_of(
      hts_span_at(lt, hts_min_size(TAG_KIND_WINDOW, (size_t) (end - lt))));
  hts_tag tag;
  const char *from;
  const char *to;

  ps->tag.lax = HTS_FALSE;
  if (hts_tag_read(&page, lt, &tag) &&
      (tag.kind == HTS_TAG_START || tag.kind == HTS_TAG_END)) {
    ps->tag.kind = tag.kind;
    from = tag.name.p;
  } else {
    // TODO: "< style>" and "<!x" keep the lax read until the reader ends tags
    for (from = lt + 1; from < end && is_space(*from); from++)
      ;
    ps->tag.kind = HTS_TAG_START;
    ps->tag.lax = HTS_TRUE;
  }
  to = tag_name_end(from, end);
  ps->tag.name = hts_span_between(from, to);
  ps->tag.attr_rest = hts_span_between(to, end);
  ps->tag.attr_at = to;
}

/* Read the open tag whole, up to stop at most. The lax read of "< meta" has no
   '<' the reader takes, so its attributes start after its name. */
static void tag_whole_read(const parse_state *const ps, const char *const stop,
                           hts_tag *const tag) {
  const char *const lt = ps->tag.intag_start;
  hts_tag_page page = hts_tag_page_of(hts_span_between(lt, stop));
  hts_span rest;
  hts_tag_attr at;

  if (!ps->tag.lax && hts_tag_read(&page, lt, tag))
    return;
  memset(tag, 0, sizeof(*tag));
  tag->kind = HTS_TAG_START;
  tag->name = ps->tag.name;
  rest = hts_span_between(ps->tag.name.p + ps->tag.name.len, stop);
  while (hts_tag_attr_next(&rest, &at))
    ;
  tag->attrs = hts_span_between(ps->tag.name.p + ps->tag.name.len, rest.p);
  tag->all = hts_span_between(lt, rest.p);
}

/* Is the cursor inside the <meta> tag read last? */
static hts_boolean in_meta_read(const parse_state *const ps) {
  return ps->tag.meta_read_end != NULL && ps->html < ps->tag.meta_read_end;
}

/* Step the walk of the last <meta> read to its first attribute name at or
   past the cursor. */
static void meta_walk(parse_state *const ps) {
  while (ps->tag.meta_next != NULL && ps->tag.meta_next < ps->html) {
    hts_tag_attr at;

    ps->tag.meta_next =
        hts_tag_attr_next(&ps->tag.meta_rest, &at) ? at.name.p : NULL;
  }
}

/* Does the value start as a refresh does, with a delay then ';' or ','? Then
   it is no URL. */
static hts_boolean refresh_shaped(const hts_span v) {
  size_t i = 0;
  size_t digits;

  while (i < v.len && is_realspace(v.p[i]))
    i++;
  digits = i;
  while (i < v.len && (hts_isdigit((unsigned char) v.p[i]) || v.p[i] == '.'))
    i++;
  if (i == digits)
    return HTS_FALSE;
  while (i < v.len && is_realspace(v.p[i]))
    i++;
  return i < v.len && (v.p[i] == ';' || v.p[i] == ',');
}

/* Is the cursor inside the last <meta> read, but not at one of its attribute
   names? A word there is no attribute. */
static hts_boolean in_meta_value(parse_state *const ps) {
  const hts_span t = ps->tag.meta_tag;

  if (t.len == 0 || ps->html < t.p || ps->html >= t.p + t.len)
    return HTS_FALSE;
  meta_walk(ps);
  return ps->html != ps->tag.meta_next;
}

/* Does s hold word, compared without case? */
static hts_boolean span_holds_ci(hts_span s, const hts_span word) {
  for (; s.len >= word.len; s = hts_span_skip(s, 1)) {
    if (hts_span_starts_with_ci(s, word))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Read the <meta> tag just opened: is it a refresh, and does it ask robots not
   to follow this page's links? One opened inside another tag is text. */
static void meta_read(parse_state *const ps, httrackp *const opt,
                      const htsblk *const r, const int ptr,
                      const hts_boolean in_tag) {
  hts_tag tag;
  hts_tag_attr at;

  // a '<' inside an earlier <meta> is no tag, and reading it again is quadratic
  if (in_meta_read(ps))
    return;
  tag_whole_read(ps, r->adr + r->size, &tag);
  ps->tag.meta_read_end = tag.all.p + tag.all.len;
  if (tag.kind != HTS_TAG_START || !hts_tag_is(&tag, "meta"))
    return;
  ps->tag.meta_tag = tag.all;
  // to the end of all: the attribute a cut touches still starts a word (Q4)
  ps->tag.meta_rest = hts_span_between(tag.attrs.p, tag.all.p + tag.all.len);
  ps->tag.meta_next =
      hts_tag_attr_next(&ps->tag.meta_rest, &at) ? at.name.p : NULL;
  if (!ps->tag.lax && !in_tag && hts_tag_find(&tag, "content", &at)) {
    hts_tag_attr equiv;

    if (hts_tag_find(&tag, "http-equiv", &equiv) &&
        hts_tag_value_is(&equiv, "refresh")) {
      ps->tag.meta_refresh_at = at.name.p;
      ps->tag.meta_refresh_end = at.value.p + at.value.len;
    }
  }
  // "<meta name=robots/>" means robots
  if (opt->robots && !in_tag && !ps->page.nofollow &&
      hts_tag_find(&tag, "name", &at) &&
      (hts_tag_value_is(&at, "robots") || hts_tag_value_is(&at, "robots/")) &&
      hts_tag_find(&tag, "content", &at) &&
      span_holds_ci(at.value, hts_span_of("nofollow"))) {
    hts_log_print(opt, LOG_WARNING,
                  "Link %s%s not scanned (follow robots meta tag)",
                  adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
    ps->page.nofollow = 1; // follow no link of this page
  }
}

/* Start the tag this '<' opens, or the comment a '<!--' opens, and emit the
   footer at the first <head>, <body> or <meta>, and at </html>. */
static void parse_tag_open(parse_state *const ps, httrackp *const opt,
                           const htsblk *const r, const int ptr,
                           char *const codebase) {
  const hts_boolean in_tag = ps->tag.intag;

  ps->tag.intag = 1;
  ps->tag.quoted_value_end = NULL; // no value of an earlier tag holds this one
  ps->tag.intag_start = ps->html;
  for (ps->tag.intag_name = ps->html + 1; is_realspace(*ps->tag.intag_name);
       ps->tag.intag_name++)
    ;
  // set first, because at_tag_attr() and tag_name_is() read it
  ps->tag.nested = in_tag;
  if (ps->tag.nested) {
    // the name skips blanks and quotes, then runs over letters, digits and '/'
    const char *from = ps->html + 1;
    const char *to;

    while (is_space(*from))
      from++;
    to = from;

    if (ps->tag.intag_start_valid) // move the old walk up to this '<'
      (void) at_tag_attr(ps, r);
    while (hts_isalnum((unsigned char) *to) || *to == '/')
      to++;
    ps->tag.nested_name = hts_span_between(from, to);
  }
  // the old walk passes this '<' only when it sits inside a value
  if (ps->html >= ps->tag.attr_scan)
    ps->tag.attr_scan = ps->tag.intag_name;
  tag_name_read(ps, r);
  ps->tag.intag_start_valid = 1;
  codebase[0] = '\0'; // a codebase belongs to one tag

  if (tag_name_is(ps, "meta"))
    meta_read(ps, opt, r, ptr, in_tag);

  // a footer inside <title> or <textarea> would show as text
  if ((opt->getmode & HTS_GETMODE_HTML) && !in_rcdata_element(ps, in_tag, r)) {
    int p = 0;
    switch (ps->page.emited_footer) {
    case 0:
      // emit footer and charset early, at the first <head>, <body> or <meta>
      // FIXME: this emits before <head> rather than inside it
      if (tag_read_is(ps, HTS_TAG_START, "head") ||
          tag_read_is(ps, HTS_TAG_START, "body") ||
          tag_read_is(ps, HTS_TAG_START, "meta")) {
        p = 1;
        ps->page.emited_footer++;
      } else if (tag_read_is(ps, HTS_TAG_END, "html")) {
        ps->page.bare_html_end = HTS_TRUE;
      }
      break;
    case 1:
      // the footer again before </html>
      p = tag_read_is(ps, HTS_TAG_END, "html");
      if (p)
        ps->page.emited_footer++;
      break;
    }

    if (p != 0)
      parse_emit_footer(ps, opt, r, ptr);
  }
  // <!-- opens a comment, not a tag
  if (*(ps->html + 1) == '!')
    if (*(ps->html + 2) == '-')
      if (*(ps->html + 3) == '-') {
        ps->tag.intag = 0;
        ps->script.incomment = 1;
        ps->tag.intag_start_valid = 0;
      }
}

/* Does s open the tag named tag (A-Z folded), as script or style text reads
   it? A \v or the page end does not count. */
static hts_boolean raw_text_tag(const char *s, const char *tag) {
  return hts_skip_prefix_ci(&s, tag) && *s != '\0' &&
         strchr("\t\n\f\r />", *s) != NULL;
}

/* Where does a browser end the script or style text starting at s? Returns
   the '<' of its end tag, or end. After "<!--", a "<script" in script text
   nests, and the next "</script" closes only it; "-->" undoes both. */
static const char *raw_text_end(const char *s, const char *const end,
                                const hts_boolean css) {
  hts_boolean escaped = HTS_FALSE, nested = HTS_FALSE;

  for (; s < end; s++) {
    if (*s == '<') {
      if (css) {
        if (raw_text_tag(s, "</style"))
          return s;
      } else if (strncmp(s, "<!--", 4) == 0) {
        escaped = HTS_TRUE; // no skip: "<!-->" ends on these same dashes
      } else if (raw_text_tag(s, "<script")) {
        nested = escaped;
      } else if (raw_text_tag(s, "</script")) {
        if (!nested)
          return s;
        nested = HTS_FALSE;
      }
    } else if (*s == '-' && strncmp(s, "-->", 3) == 0) {
      escaped = nested = HTS_FALSE;
    }
  }
  return end;
}

/* Does a tag named tag (with its '<') start in [s, end)? */
static hts_boolean raw_text_tag_in(const char *s, const char *const end,
                                   const char *tag) {
  for (; s < end; s++)
    if (*s == '<' && raw_text_tag(s, tag))
      return HTS_TRUE;
  return HTS_FALSE;
}

/* Is the '>' at gt the end of the comment opened at start? A browser ends one
   at "-->", and at "--!>" if those two dashes are not the ones of "<!--". */
static hts_boolean comment_ends_at(const char *gt, const char *start) {
  return (gt[-1] == '-' && gt[-2] == '-') ||
         (gt - start >= 7 && gt[-1] == '!' && gt[-2] == '-' && gt[-3] == '-');
}

/* Is the open tag a <script> or <style>, as the name rule of its kind reads
   it? */
static hts_boolean raw_text_open(const parse_state *const ps,
                                 const char *const name) {
  // a nested name keeps the '/' of "<style/>", so the byte after it decides
  return ps->tag.nested ? raw_text_tag(ps->tag.nested_name.p, name)
                        : tag_name_is(ps, name);
}

/* End the tag, event handler or comment this '>' closes, entering a script
   or style body. */
static void parse_tag_close(parse_state *const ps, const httrackp *const opt,
                            const htsblk *const r) {
  if (ps->script.inscript_tag) {
    ps->script.inscript_tag = ps->script.inscript = 0;
    // reset the automaton on exit or its state leaks into plain HTML
    script_state_reset(ps, ps->html);
    ps->script.inscriptgen = 0;
    ps->tag.intag = 0;
    ps->script.incomment = 0;
    ps->tag.intag_start_valid = 0;
    ps->tag.intag_name = NULL;
    if (opt->parsedebug) {
      sink_add(&ps->sink, "<@@ /inscript @@>");
    }
  } else if (!ps->script.incomment) {
    ps->tag.intag = 0;

    const char *const end = r->adr + r->size;
    hts_boolean css = HTS_FALSE;
    const char *body_end = NULL;

    if (ps->tag.intag_start_valid) {
      // "< style>" stays a tag, as on master, but "<style-x>" is none
      css = !raw_text_open(ps, "script");
      if (!css || raw_text_open(ps, "style"))
        body_end = raw_text_end(ps->html + 1, end, css);
    }

    // enter the script or style body only now, once its src= is parsed; a
    // "/>" with no end tag before the next start tag is <svg> content: no body
    if (body_end != NULL &&
        (ps->html[-1] != '/' ||
         (body_end != end && !raw_text_tag_in(ps->html + 1, body_end,
                                              css ? "<style" : "<script")))) {
      ps->script.inscript_name = css ? "style" : "script";
      ps->script.incss = css ? 1 : 0;
      ps->script.body_end = body_end;
      ps->script.inscript = 1;
      script_state_reset(ps, ps->html + 1);
      hts_tag tag;

      tag_whole_read(ps, ps->html + 1, &tag);
      ps->script.js_literals = script_tag_is_js(&tag);
      ps->tag.intag = 1; // as after a <script> tag
      // the body is code, so the tag start is spent
      ps->tag.intag_start_valid = 0;
      if (opt->parsedebug) {
        sink_add(&ps->sink, "<@@ inscript @@>");
      }
    }
  } else {
    // the comment ends here, at "-->" or at "--!>"
    if (comment_ends_at(ps->html, ps->tag.intag_start)) {
      ps->tag.intag = 0;
      ps->script.incomment = 0;
      ps->tag.intag_start_valid = 0;
      ps->tag.intag_name = NULL;
    }
#if GT_ENDS_COMMENT
    /* wrong comment ending */
    else {
      // browsers accept <!-- foo > when no comment end follows in the page
      if (!ps->script.comment_unclosed &&
          (ps->script.comment_close == NULL ||
           ps->script.comment_close < ps->html)) {
        const char *const end = r->adr + r->size;
        const char *gt = ps->html;

        // not strchr: ASan's strict_string_checks would rescan the tail per '>'
        do {
          gt = memchr(gt + 1, '>', (size_t) (end - (gt + 1)));
        } while (gt != NULL && !comment_ends_at(gt, ps->tag.intag_start));
        ps->script.comment_close = gt;
        if (ps->script.comment_close == NULL)
          ps->script.comment_unclosed = HTS_TRUE;
      }
      if (ps->script.comment_unclosed) {
        ps->tag.intag = 0;
        ps->script.incomment = 0;
        ps->tag.intag_start_valid = 0;
        ps->tag.intag_name = NULL;
      }
    }
#endif
  }
}

/* Step past the scanned byte, then skip plain text to the next '<'. */
static void parse_advance(parse_state *const ps, const htsblk *const r,
                          const int ptr) {
  const char *html = ps->html;

  html++; // automate will be checked next loop
  // lastsaved <= html <= r->adr + r->size at the flush: never the NUL
  if (html > r->adr + r->size) {
    html = r->adr + r->size;
    if (ps->lastsaved > html) // a skipped base href ends past the NUL
      ps->lastsaved = html;
  }

  if (ptr > 0) {
    if ((!ps->tag.intag)              /* Not in tag */
        && (!ps->script.inscript)     /* Not in (java)script */
        && (!ps->page.in_media)       /* Not in media */
        && (!ps->script.incomment)    /* Not in comment (<!--) */
        && (!ps->script.inscript_tag) /* Not in tag with script inside */
    ) {
      /* Not at the end */
      if (html - r->adr < r->size) {
        /* Not on a starting tag yet */
        if (*html != '<') {
          /* not strchr: the page may hold NUL bytes */
          const char *adr_next = html;

          while (*adr_next != '<' && (adr_next - r->adr) < r->size) {
            adr_next++;
          }
          /* no tag left: jump close to the end */
          if (*adr_next != '<') {
            if (html - r->adr < r->size - 4 && r->size > 4) {
              html = r->adr + r->size - 2;
            }
          } else {
            html = adr_next;
          }
        }
      }
    }
  }
  ps->html = html;
}

/* Copy what was scanned to the sink, and end the parse once the sink is out
   of memory, failing the page rather than the crawl. */
static void parse_flush(parse_state *const ps, const htsblk *const r) {
  HT_add_adr;
  ps->lastsaved = ps->html; // one past the last byte written
  if (ps->sink.oom) {
    ps->html = r->adr + r->size;
  }
}

/* Time limit, progress and user polling, once per loop pass. Returns
   HTS_FALSE when the user asked to exit. */
static hts_boolean parse_poll(parse_state *const ps, httrackp *const opt,
                              struct_back *const sback, cache_back *const cache,
                              htsmoduleStructExtended *const stre,
                              const htsblk *const r, const int ptr,
                              const int numero_passe) {
  if (ps->page.back_add_stats != opt->state.back_add_stats) {
    ps->page.back_add_stats = opt->state.back_add_stats;

    /* A cap sets the stop, so the rest of the page gets external links. */
    (void) back_checkmirror(opt);
  }
  // progress, for the shell
  if (r->size)
    opt->state._hts_in_html_done =
        (int) ((100 * (LLint) (ps->html - r->adr)) / (LLint) r->size);
  if (opt->state._hts_in_html_poll) {
    opt->state._hts_in_html_poll = 0;
    // wait, then fill the backing cache
    back_wait(sback, opt, cache, HTS_STAT.stat_timestart);
    back_fillmax(sback, opt, cache, ptr, numero_passe);

    if (!hts_loop_tick(sback, opt, 0, ptr)) {
      hts_log_print(opt, LOG_ERROR, "Exit requested by shell or user");
      /* a fault's -1, set in back_wait above, must survive the quit */
      (void) hts_cas_int(stre->exit_xh_, 0, 1);
      return HTS_FALSE;
    } else if (opt->state._hts_cancel == 1) {
      ps->page.nofollow = 1; // gentler than exiting
      opt->state._hts_cancel = 0;
    }
  }
  // refresh the backing system each 2 seconds
  if (engine_stats_tick(&ps->page.stats_calls)) {
    back_wait(sback, opt, cache, HTS_STAT.stat_timestart);
    back_fillmax(sback, opt, cache, ptr, numero_passe);
  }
  return HTS_TRUE;
}

/* Dirty parsing (-%P), the last resort: take any quoted string that looks
   like a link, even outside an attribute. On success sets lk->valid_p and
   lk->module_base, and always updates parseall_lastc. POS_PREV is the script
   automaton state before this byte. */
static HTS_ALWAYS_INLINE void parse_dirty_scan(parse_state *const ps,
                                               parse_link *const lk,
                                               httrackp *const opt,
                                               const htsblk *const r,
                                               const INSCRIPT pos_prev) {
  hts_boolean noparse = HTS_FALSE;

  /* a script byte counts only inside a string */
  if (ps->script.inscript &&
      (ps->script.inscript_state_pos != INSCRIPT_INQUOTE &&
       ps->script.inscript_state_pos != INSCRIPT_INQUOTE2 &&
       ps->script.inscript_state_pos != INSCRIPT_TEMPLATE)) {
    noparse = HTS_TRUE;
  }

  /* never in a plain <!-- --> */
  if ((!ps->tag.intag) && (ps->script.incomment) && (!ps->script.inscript))
    noparse = HTS_TRUE;

  if (!noparse) {
    if (!lk->p) {                                         // no link found yet
      if (ps->html != r->adr) {                           // past the first byte
        if ((*ps->html == '\"') || (*ps->html == '\'')) { // "xx.gif" 'xx.gif'
          // for example a="img.gif.. (handles comments)
          if (strchr("=(,", ps->page.parseall_lastc)) {
            const char *a = ps->html;
            char stop = *ps->html; // " or '
            int count = 0;

            a++;
            while ((*a) && (*a != '\'') && (*a != '\"') &&
                   (count < HTS_URLMAXSIZE)) {
              count++;
              a++;
            }

            // a non-empty string closed by its own quote
            if ((*a == stop) && (count < HTS_URLMAXSIZE) && (count > 0)) {
              char c;

              a++;
              while (is_taborspace(*a))
                a++;
              c = *a;
              // in-tag, an attribute value ends at its quote: no
              // delimiter required after it (mid-tag attrs, #201)
              if (strchr("),;>/+\r\n", c) ||
                  (ps->tag.intag && !ps->script.inscript &&
                   ps->tag.intag_start_valid &&
                   hts_dirty_attr_detectable(ps->html, ps->tag.intag_start))) {
                // '/' covers a value followed by a JS comment
                const hts_span value =
                    hts_span_at(ps->html + 1, (size_t) count);
                hts_boolean url_ok =
                    hts_dirty_link_is_url(opt, value, c, ps->script.inscript);

                // only the browser knows a link built by the template
                if (url_ok &&
                    ps->script.inscript_state_pos == INSCRIPT_TEMPLATE &&
                    !js_template_text_only(value)) {
                  url_ok = HTS_FALSE;
                  hts_log_print(opt, LOG_DEBUG,
                                "dirty parsing: template substitution "
                                "avoided");
                }
                if (url_ok) {

                  if (ps->tag.intag && ps->tag.intag_start_valid &&
                      ps->tag.intag_start) {
                    const char *nend;
                    const char *const name = hts_dirty_attr_name(
                        ps->html, ps->tag.intag_start, &nend);
                    const char *refused = NULL;

                    // a quote nested in a value has no name, so
                    // also ask the attribute holding it
                    if (!ps->script.inscript && !ps->script.incomment) {
                      if (name != NULL)
                        refused = hts_dirty_attr_refused(name, nend);
                      if (refused == NULL && name != NULL &&
                          hts_span_eq_ci(hts_span_between(name, nend),
                                         hts_span_of("content")) &&
                          refresh_shaped(value))
                        refused = "content";
                      if (refused == NULL && ps->tag.intag_startattr != NULL)
                        refused = hts_dirty_attr_refused(
                            ps->tag.intag_startattr,
                            ps->tag.intag_startattr +
                                strcspn(ps->tag.intag_startattr,
                                        "=" HTS_SPACES));
                    }
                    if (refused != NULL) {
                      url_ok = HTS_FALSE;
                      hts_log_print(opt, LOG_DEBUG,
                                    "dirty parsing: %s attribute "
                                    "avoided",
                                    refused);
                    } else if (name != NULL &&
                               hts_attr_is_js_binding(name, nend)) {
                      url_ok = HTS_FALSE;
                      hts_log_print(opt, LOG_DEBUG,
                                    "dirty parsing: binding "
                                    "attribute avoided");
                    }
                  }

                  // accept it, as an ordinary link
                  if (url_ok) {
                    lk->valid_p = 1;
                    lk->module_base =
                        ps->script.inscript &&
                        hts_js_quote_is_import_arg(ps->html, r->adr);
                  }
                }
              }
            }
          }
        }
      }
    } // p == 0

  } // not in comment

  /* template text holds HTML, where this byte tells a value's quote */
  if (ps->script.inscript_state_pos == pos_prev &&
      (pos_prev == INSCRIPT_START || pos_prev == INSCRIPT_TEMPLATE)) {
    // last byte seen by the parseall scan
    ps->page.parseall_lastc = *ps->html;
  }
}

/* A media link list (in_media): one link per line for LNK, or each
   blank-separated word with a known extension for AAM. Sets lk->valid_p, and
   steps ps->html past the blank for AAM. */
static void detect_media(parse_state *const ps, parse_link *const lk,
                         httrackp *const opt, const htsblk *const r) {
  if (strcmp(ps->page.in_media, "LNK") == 0) { // real media
    // a UTF-8 BOM is kept as is, not read as a link
    const char *const start =
        r->adr +
        (r->size >= 3 && memcmp(r->adr, "\xEF\xBB\xBF", 3) == 0 ? 3 : 0);
    // one link per line, starting at its first non-blank byte
    // *html, not *bol: an indented # line is a comment too
    if (ps->html >= start && !is_realspace(*ps->html) && *ps->html != '#') {
      // starts only on a non-blank byte, so each line is scanned once
      const char *bol = ps->html;

      while (bol > start && (bol[-1] == ' ' || bol[-1] == '\t'))
        bol--;
      if (bol == start || bol[-1] == '\n' || bol[-1] == '\r') {
        lk->valid_p = 1;
      }
    }
  } else if (strcmp(ps->page.in_media, "AAM") == 0) { // AAM
    if (is_space((unsigned char) ps->html[0]) &&
        !is_space((unsigned char) ps->html[1])) {
      const char *a = ps->html + 1;
      int n = 0;
      int ok = 0;
      int dot = 0;

      while (n < HTS_URLMAXSIZE / 2 && a[n] != '\0' &&
             (!is_space((unsigned char) a[n]) || !(ok = 1))) {
        if (a[n] == '.') {
          dot = n;
        }
        n++;
      }
      if (ok && dot > 0) {
        char BIGSTK tmp[HTS_URLMAXSIZE / 2 + 2];

        (void) !hts_buf_put_span(
            HTS_BUF(tmp), hts_span_at(a + dot + 1, n - dot - 1)); // n is capped
        if (is_knowntype(opt, tmp) || ishtml_ext(hts_span_of(tmp)) != -1) {
          ps->html++;
          lk->valid_p = 1;
          lk->unquoted_script = 1;
        }
      }
    }
  }
}

/* In a script: track an obj.write("...") string, whose content is parsed
   as HTML (inscriptgen). On entry, jumps ps->html to the opening quote,
   sets the automaton inside the string and records its closing quote; the
   mode ends when the cursor reaches that quote. Never touches lk. */
static HTS_ALWAYS_INLINE void detect_js_write(parse_state *const ps,
                                              httrackp *const opt,
                                              const htsblk *const r) {
  const char *const end = r->adr + r->size;

  if (ps->script.inscriptgen) {
    // the cursor has reached the string's closing quote
    if (ps->html >= ps->script.scriptgen_end) {
      ps->script.inscriptgen = 0;
    }
  } else if (ps->script.inscript_state_pos == INSCRIPT_START) {
    const char *a = ps->html;

    // ...object.write[ln]("generated html"), outside strings and comments
    if (!hts_skip_prefix_ci(&a, ".writeln") &&
        !hts_skip_prefix_ci(&a, ".write"))
      return;
    while (is_realspace(*a))
      a++;
    if (*a != '(')
      return;
    a++;
    while (is_realspace(*a))
      a++;
    if (*a != '\'' && *a != '"')
      return;

    const char q = *a;
    const char *const b = a + 1; // the string's first byte

    /* Find the closing quote. A raw line break leaves the string
       unterminated, and the </script> ending an inline script stops it. */
    for (a = b; a < end && *a != q && *a != '\n' && *a != '\r'; a++) {
      if (*a == '<' && !ps->script.inscript_locked &&
          hts_starts_with_ci(a, "</script") && a >= ps->script.body_end)
        return;
      if (*a == '\\') {
        if (end - a < 2)
          return;
        a++;                                            // the escaped byte
        if (*a == '\r' && end - a >= 2 && a[1] == '\n') // a CRLF continuation
          a++;
      }
    }
    if (a >= end || *a != q)
      return;
    const char *const close = a;
    a++;
    while (is_realspace(*a))
      a++;
    // accept ("code") only, never ("code"+var)
    if (*a != ')')
      return;

    // HTML generated inside javascript inside HTML: parse it with the
    // standard rules, the automaton inside the string it skipped into.
    ps->script.inscriptgen = 1;
    ps->script.scriptgen_end = close;
    ps->script.inscript_state_pos =
        q == '"' ? INSCRIPT_INQUOTE2 : INSCRIPT_INQUOTE;
    ps->html = b - 1; // the automaton reads b next

    if ((opt->debug > 1) && (opt->log != NULL)) {
      char str[64];

      hts_log_print(opt, LOG_DEBUG,
                    "active code (%s) detected in javascript: %s", "parse",
                    text_excerpt(opt, HTS_BUF(str),
                                 hts_span_at(b, (size_t) (a - b)), 32));
    }
  }
}

/* In a tag, or in HTML generated by a script: find an attribute holding
   a link, an event handler or a robots meta. May move ps->html into a
   handler, swap an applet's codebase= in the page bytes, and set nofollow. */
static HTS_ALWAYS_INLINE void detect_tag_attr(parse_state *const ps,
                                              parse_link *const lk,
                                              httrackp *const opt,
                                              htsmoduleStruct *const str,
                                              const htsblk *const r) {
  // as in a browser, "<img/src=" splits two words and a \v joins them
  const char prev = ps->html[-1];

  // TODO: drop once attributes come from the reader (Q9)
  if (in_meta_value(ps))
    return;
  // an attribute glued to a '/' (a quote is a blank); never after a nested '<'
  const hts_boolean joined = prev == '/' && ps->tag.intag_start_valid &&
                             !ps->tag.nested && at_tag_attr(ps, r);
  const char prevc = joined ? ' ' : prev;

  // past this gate a name follows a blank or '<', so no match rechecks it
  if (prev == '<' || (is_space(prev) && (prev != '\v' || ps->tag.nested)) ||
      joined) {
    // <a href=..: an HTML link
    lk->p = __rech_tageq(ps->html, "href");
    if (lk->p) { // is it a <base href>?
      if ((ps->tag.intag_start_valid) && tag_name_is(ps, "base")) {
        if (at_tag_attr(ps, r)) {
          lk->p_type = HTS_LINK_BASE;
        } else {
          lk->p = 0; // a word in a quoted value
        }
      }
    }
    // xml:base is document-wide, and xml:base="" would end a script string
    if (lk->p == 0 && !ps->script.inscriptgen && ps->tag.intag_start_valid) {
      const int p = __rech_tageq(ps->html, "xml:base");

      if (p != 0 && at_tag_attr(ps, r)) {
        lk->p = p;
        lk->p_type = HTS_LINK_BASE;
        lk->p_xmlbase = HTS_TRUE;
      }
    }

    /* The other attributes that may hold a link */
    const hts_attr *const at =
        lk->p == 0
            ? hts_attr_match(ps->html, prevc, !ps->script.inscript, &lk->p)
            : NULL;
    const hts_boolean is_script_attr =
        at != NULL &&
        (at->kind == HTS_ATTR_EVENT || at->kind == HTS_ATTR_STYLE);

    if (at != NULL) {
      switch (at->kind) {
      case HTS_ATTR_LINK:
        lk->dataattr_p = strncmp(at->name, "data-", 5) == 0;
        /* A temporary hack to avoid archive=foo.jar,bar.jar */
        if (strcmp(at->name, "archive") == 0) {
          lk->archivetag_p = 1;
        }
        /* srcset: a comma-list of candidate URLs, each split
           out and rewritten below (#235, #236) */
        else if (strcmp(at->name, "srcset") == 0 ||
                 strcmp(at->name, "data-srcset") == 0) {
          lk->srcset_p = 1;
        }
        break;
      case HTS_ATTR_REFRESH:
        // <meta http-equiv="Refresh" content="3;URL=a.html">
        if (ps->html == ps->tag.meta_refresh_at) {
          lk->p_searchMETAURL = 1;
        } else {
          lk->p = 0; /* cancel */
        }
        break;
      case HTS_ATTR_LEAVE:
        /* rewrite the link, never capture it */
        lk->p_nocatch = 1;
        break;
      default:
        break;
      }
    }

    /* Events, but not inside document.write */
    if ((lk->p == 0 || is_script_attr) && !ps->script.inscript) {
      /* not in the table: any other onXxx= */
      if (lk->p == 0) {
        if ((*ps->html == 'o') && (*(ps->html + 1) == 'n') &&
            isUpperLetter(*(ps->html + 2))) {
          while ((lk->p < 64) && hts_isalpha((unsigned char) ps->html[lk->p]))
            lk->p++;
          if (lk->p < 64) {
            while (is_space(ps->html[lk->p]))
              lk->p++;
            if (ps->html[lk->p] == '=')
              lk->p++;
            else
              lk->p = 0;
          } else
            lk->p = 0;
        }
      }
      /* an event handler was found */
      if (lk->p) {
        const char *v = ps->html + lk->p;

        /* the quote that ends it */
        ps->script.inscript_tag_lastc = *v;
        while (v < r->adr + r->size && is_realspace(*v))
          v++;
        if (v < r->adr + r->size && (*v == '"' || *v == '\''))
          ps->script.handler_value_end = handler_end_at(v + 1, *v, r);
        else
          ps->script.handler_value_end = handler_end_at(v, '\0', r);
        ps->html += lk->p /*+ 1*/; /* skip */
        /* now inside JavaScript code */
        ps->script.inscript_name = "";
        ps->script.incss = at != NULL && at->kind == HTS_ATTR_STYLE;
        ps->script.inscript = ps->script.inscript_tag = 1;
        script_state_reset(
            ps, v < r->adr + r->size && (*v == '"' || *v == '\'') ? v + 1 : v);
        ps->script.js_literals =
            handler_is_plain_js(ps->html, ps->script.handler_value_end);
        ps->script.brackets.entities = HTS_TRUE;
        if (opt->parsedebug) {
          sink_add(&ps->sink, "<@@ inscript @@>");
        }
      }
      lk->p = 0; /* never start a link here, whatever happened */
    }
    // <applet code=..: a Java applet
    if (lk->p == 0) {
      lk->p = __rech_tageq(ps->html, "code");
      if (lk->p) {
        // a real attribute of an <applet>: inside a quoted value, a plain link
        if ((ps->tag.intag_start_valid) && tag_name_is(ps, "applet") &&
            at_tag_attr(ps, r)) {
          // the codebase is written before it
          lk->p_type = HTS_LINK_APPLET_CODE;
          lk->add_class = 1; // add .class if missing

          // A codebase= after code= is swapped before it, moving whole
          // attributes so no quoted value is cut.
          {
            /* '>' must be within this many bytes */
            const size_t window = 1000;
            hts_span rest = hts_span_at(
                ps->html,
                hts_min_size(window, (size_t) (r->adr + r->size - ps->html)));
            const char *const end = rest.p + rest.len;
            const char *a = NULL;
            const char *b = end;
            hts_tag_attr at;

            if (ps->tag.nested) { // the old walk
              a = tag_attr_find(ps->html, end, "codebase");
              b = tag_attr_find(a, end, NULL); // end when a is end or the '>'
            } else {
              while (hts_tag_attr_next(&rest, &at)) {
                if (a == NULL && at.quote != HTS_TAG_NO_VALUE &&
                    hts_span_eq_ci(at.name, hts_span_of("codebase")))
                  a = at.name.p;
              }
              // the walk stops at the '>', at the '/' of "/>", or at end
              if (rest.len != 0) // at end, *rest.p is past the window
                b = *rest.p == '/' ? rest.p + 1 : rest.p;
            }
            // the swap drops the byte before codebase=, so it must be a blank
            if (a != NULL && is_realspace(a[-1])) {
              if (b < end) {
                char BIGSTK tempo[HTS_URLMAXSIZE * 2];
                const size_t offset = ps->html - r->adr;
                char *const modify = &r->adr[offset];
                assertf(modify == ps->html);

                tempo[0] = '\0';
                strncatbuff(tempo, a, b - a);
                strcatbuff(tempo, " ");
                strncatbuff(tempo, ps->html, a - ps->html - 1);
                // pad with spaces to the tag's exact length
                while (strlen(tempo) < (size_t) (b - ps->html))
                  strcatbuff(tempo, " ");
                // no error?
                if (strlen(tempo) == (size_t) (b - ps->html)) {
                  // overwrites the tag in place, so no NUL
                  memcpy(modify, tempo, strlen(tempo));
                  if (ps->served != NULL) { // swap the served bytes alike
                    char *const raw = ps->served + offset;
                    const size_t head = a - ps->html - 1, tail = b - a;

                    memcpy(tempo, raw, head);
                    memmove(raw, raw + head + 1, tail);
                    raw[tail] = ' ';
                    memcpy(raw + tail + 1, tempo, head);
                  }
                  /* the tag changed: walk on from the moved codebase= */
                  ps->page.fetch_tag.name = NULL;
                  ps->tag.attr_rest =
                      hts_span_between(ps->html, r->adr + r->size);
                  lk->p = 0; // the link moved, so drop it
                  lk->p_type = HTS_LINK_PLAIN;
                  lk->add_class = 0;
                }
              }
            }
          }
        }
      }
    }
    // rewritten but not fetched, even when the .class is skipped
    if (lk->p == 0) {
      lk->p = __rech_tageq(ps->html, "codebase");
      if (lk->p) {
        // a real attribute of an <applet>
        if ((ps->tag.intag_start_valid) && tag_name_is(ps, "applet") &&
            at_tag_attr(ps, r)) {
          lk->p_type = HTS_LINK_CODEBASE;
        } else
          lk->p = -1; // stop looking
      }
    }
  }
}

/* In a script body: leave it on its end tag, or find a link at the
   start of a JS token. */
static HTS_ALWAYS_INLINE void detect_script(parse_state *const ps,
                                            parse_link *const lk,
                                            httrackp *const opt,
                                            const htsblk *const r) {
  assertf(ps->script.inscript_name != NULL);
  if (*ps->html == '/' &&
      ((hts_starts_with_ci(ps->html, "/script") &&
        hts_starts_with_ci(ps->script.inscript_name, "script")) ||
       (hts_starts_with_ci(ps->html, "/style") &&
        hts_starts_with_ci(ps->script.inscript_name, "style"))) &&
      ps->script.inscript_locked == 0) {
    // a real tag, and not before the one a browser ends the body at?
    if (ps->html[-1] == '<' && ps->html > ps->script.body_end) {
      ps->script.inscript = 0;
      ps->script.inscriptgen = 0;
      script_state_reset(ps, ps->html);
      if (opt->parsedebug) {
        sink_add(&ps->sink, "<@@ /inscript @@>");
      }
    }
  } else if (ps->script.inscript_state_pos == INSCRIPT_START) {
    /* Script analyzing: foo="url", foo("url"), foo(url),
       foo "url" */
    hts_js_link jslink;

    if (hts_js_scan_link(opt, ps->html, r->adr, ps->script.inscript_tag,
                         ps->script.inscript_tag_lastc, ps->script.incss,
                         &jslink)) {
      if ((opt->debug > 1) && (opt->log != NULL)) {
        char str[64];

        hts_log_print(opt, LOG_DEBUG, "link detected in javascript: %s",
                      text_excerpt(opt, HTS_BUF(str),
                                   hts_span_at(ps->html + jslink.offset,
                                               (size_t) jslink.length),
                                   32));
      }
      // a non-zero p: the string is a link
      lk->p = jslink.offset;
      lk->module_base = jslink.is_module;
      lk->escape_parens = jslink.escape_parens;
      lk->entity_end = jslink.entity_quote;
      if (jslink.unquoted_end != '\0')
        lk->ending_p = jslink.unquoted_end;
    }
  }
}

/* LOG_WARNING once a page, then LOG_DEBUG: no limit counts the log. */
static int warn_once_level(hts_boolean *const warned) {
  const int level = *warned ? LOG_DEBUG : LOG_WARNING;

  *warned = HTS_TRUE;
  return level;
}

/* Under --clean-urls, write a link to a saved index.html as its folder, and
   the page's own folder as "./", since a link is never empty. */
static void clean_urls_link(const httrackp *opt, hts_buf link) {
  const size_t dl = sizeof(DEFAULT_HTML) - 1;
  const size_t len = strlen(link.p);

  if (!opt->clean_urls || len < dl ||
      strcmp(link.p + len - dl, DEFAULT_HTML) != 0 ||
      (len > dl && link.p[len - dl - 1] != '/'))
    return;
  link.p[len - dl] = '\0';
  if (link.p[0] == '\0')
    (void) !hts_buf_try_cpy(link, "./");
}

/* Write the captured link into the output as opt->urlmode asks. Writes
   ps->sink and ps->lastsaved, and updates *ADD_CLASS_DOTS_TO_PATCH_IO.
   Returns EADR, moved past the attribute for a <base>. */
static const char *
capture_rewrite(parse_state *const ps, const parse_link *const lk,
                httrackp *const opt, const htsblk *const r, const int ptr,
                const hts_boolean from_parent, const lien_adrfilsave *const afs,
                const int forbidden_url, const char *const lien,
                const char *eadr, int *const add_class_dots_to_patch_io,
                const char quote, const int noquote, const char *const p_flush,
                const char *const sf_tag, const int sf_tagless_body,
                const char *const tag_attr_start) {
  int add_class_dots_to_patch = *add_class_dots_to_patch_io;

  if (link_role_is_base(lk->p_type)) { // skip it
    /* An emptied base href leaves <base >, which means "no
       base" and stops a framework that requires one (Angular
       throws). An empty href keeps the document itself as the
       base, so every reference resolves as it did. */
    if (lk->p_type == HTS_LINK_BASE)
      sink_add(&ps->sink, lk->p_xmlbase ? "xml:base=\"\"" : "href=\"\"");
    // resume at the attribute's end, not at a '#' inside it
    {
      const char *const end = r->adr + r->size;
      const char *a = eadr - 1;

      if (quote != '\0') {
        while (a < end && *a != quote)
          a++;
        if (a < end)
          eadr = a + 1;
        else if (eadr < end)
          eadr = end;
        ps->lastsaved = eadr;
      } else {
        // in a script, stop at any '\', which may escape the closing quote
        while (a < end && !is_realspace(*a) && *a != '>' &&
               !(noquote && (*a == '"' || *a == '\'')) &&
               !(ps->script.inscript && *a == '\\'))
          a++;
        // leave the terminator to the main loop
        if (a != eadr - 1)
          eadr = a;
        ps->lastsaved = a;
      }
    }
  }
  /* */
  else if (opt->urlmode == HTS_URLMODE_ABSOLUTE) {
    // -K strips a scheme word from an adr with no "//"
    sink_add_absolute_url(&ps->sink, afs->af.adr, afs->af.fil, opt->passprivacy,
                          HTS_FALSE);
    // the caller's ++ skips the quote
    ps->lastsaved = eadr - 1;
    /* */
  } else if (opt->urlmode == HTS_URLMODE_KEEP_ORIGINAL) {
    /* */
    /* leave the link 'as is' */
    /* otherwise it depends on internal or external */
  } else if (forbidden_url == 1) { // not fetched: an external link
    /* Not only output: also writes external.html or .gif. */
    if (ps->sink.enabled) {
      if (lk->p_type != HTS_LINK_APPLET_CODE) { // not a class
        if (!opt->external) {
          sink_add_absolute_url(&ps->sink, afs->af.adr, afs->af.fil,
                                opt->passprivacy, HTS_TRUE);
        } else { // external page: link to an error page
          const char *cat_name = NULL;
          const char *cat_data = NULL;
          int cat_nb = 0;
          int cat_data_len = 0;
          switch ((link_has_authority(afs->af.adr))
                      ? 1
                      : ((hts_lastchar(afs->af.fil) == '/')
                             ? 1
                             : (ishtml(opt, afs->af.fil)))) {
          case 1:
          case -2: // html or directory
            if (opt->getmode & HTS_GETMODE_HTML) {
              cat_name = "external.html";
              cat_nb = 0;
              cat_data = HTS_DATA_UNKNOWN_HTML;
              cat_data_len = HTS_DATA_UNKNOWN_HTML_LEN;
            }
            break;
          default: { // anything else: asp, cgi, images..
            char BIGSTK mime[HTS_MIMETYPE_SIZE];

            // A name the mime table calls an image gets a
            // GIF, not a broken <img>.
            if (get_httptype_sized(opt, mime, sizeof(mime), afs->af.fil, 0) &&
                hts_starts_with_ci(mime, "image/")) {
              cat_name = "external.gif";
              cat_nb = 1;
              cat_data = HTS_DATA_UNKNOWN_GIF;
              cat_data_len = HTS_DATA_UNKNOWN_GIF_LEN;
            } else {
              cat_name = "external.html";
              cat_nb = 0;
              cat_data = HTS_DATA_UNKNOWN_HTML;
              cat_data_len = HTS_DATA_UNKNOWN_HTML_LEN;
            }
            break;
          }
          } // html,gif

          char BIGSTK save[HTS_URLMAXSIZE * 2];
          char BIGSTK tempo[HTS_URLMAXSIZE * 2];

          strcpybuff(save, StringBuff(opt->path_html_utf8));
          strcatbuff(save, cat_name);
          if (lienrelatif(HTS_BUF(tempo), save,
                          heap_relative_sav(opt, ptr, from_parent)) == 0) {
            /* Never escape high-chars (we don't know the
             * encoding!!) */
            inplace_escape_uri_utf(HTS_SIZED(tempo)); // escape with %xx
            sink_add_htmlescaped(&ps->sink, tempo);
            sink_add(&ps->sink, "?link=");

            sink_add_absolute_url(&ps->sink, afs->af.adr, afs->af.fil,
                                  opt->passprivacy, HTS_TRUE);
          }
          // write the placeholder file?
          if (verif_external(opt, cat_nb)) {
            FILE *fp = filecreate(
                &opt->state.strc,
                hts_optpath(opt, StringBuff(opt->path_html_utf8), cat_name));
            if (fp) {
              if (cat_data_len == 0) { // text
                verif_backblue(opt, StringBuff(opt->path_html_utf8));
                fprintf(fp, "%s%s",
                        "<!-- Created by HTTrack Website "
                        "Copier/" HTTRACK_VERSION " " HTTRACK_AFF_AUTHORS
                        " -->" LF,
                        cat_data);
              } else { // data
                (void) hts_fwrite_exact(cat_data, (size_t) cat_data_len, fp);
              }
              fclose(fp);
              hts_owned_note(
                  opt,
                  hts_optpath(opt, StringBuff(opt->path_html_utf8), cat_name),
                  HTS_OWNED_THIS_RUN);
              usercommand(
                  opt, 0, NULL,
                  hts_optpath(opt, StringBuff(opt->path_html_utf8), cat_name),
                  "", "");
            }
          }
        } // external
      } else { // a bare java class name
        // as below: copy codebase and base
        if (p_flush) {
          char BIGSTK tempo[HTS_URLMAXSIZE * 2];
          char BIGSTK tempo_pat[HTS_URLMAXSIZE * 2];

          // compute the path
          tempo_pat[0] = '\0';
          strcpybuff(tempo, afs->af.fil);
          {
            char *a = strrchr(tempo, '/');

            // Example: we converted code="x.y.z.foo.class" into
            // "x/y/z/foo.class" we have to do the contrary now
            if (add_class_dots_to_patch > 0) {
              while ((add_class_dots_to_patch > 0) && (a)) {
                *a = '.'; // convert "false" java / into .
                add_class_dots_to_patch--;
                a = strrchr(tempo, '/');
              }
              // if add_class_dots_to_patch, this is because there is a
              // problem!!
              if (add_class_dots_to_patch) {
                hts_log_print(
                    opt, LOG_WARNING,
                    "Error: can not rewind java path %s, check html code",
                    tempo);
              }
            }
            // Cut path/filename
            if (a) {
              char BIGSTK tempo2[HTS_URLMAXSIZE * 2];

              strcpybuff(tempo2, a + 1);                      // file
              strncatbuff(tempo_pat, tempo, (a - tempo) + 1); // path
              strcpybuff(tempo, tempo2);                      // file
            }
          }

          // write codebase="path"
          if (strnotempty(tempo_pat)) {
            sink_add(&ps->sink, "codebase=\"");
            sink_add_absolute_url(&ps->sink, afs->af.adr, tempo_pat,
                                  opt->passprivacy, HTS_TRUE);
            sink_add(&ps->sink, "\" ");
          }

          /* The page picks this span's width, so it
             goes to the growable output. */
          if (p_flush > ps->lastsaved) {
            sink_add_n(&ps->sink,
                       hts_span_at(served_at(ps->served, r, ps->lastsaved),
                                   htssafe_strnlen_(
                                       ps->lastsaved,
                                       (size_t) (p_flush - ps->lastsaved))));
          }
          sink_add_url_htmlescaped(&ps->sink, tempo);
        }
      }
    }
    ps->lastsaved = eadr - 1;
  } else if (opt->mimehtml) {
    char BIGSTK cid[HTS_URLMAXSIZE * 3];

    sink_add(&ps->sink, "cid:");
    make_content_id(afs->af.adr, afs->af.fil, HTS_BUF(cid));
    sink_add_htmlescaped(&ps->sink, cid);
    // last written + 1, before the ++ that follows
    ps->lastsaved = eadr - 1;
  } else if (opt->urlmode == HTS_URLMODE_ABSOLUTE_URI) {
    sink_add_url_htmlescaped(&ps->sink, afs->af.fil);
    ps->lastsaved = eadr - 1; // resume copying at the closing quote
  } else if (opt->urlmode == HTS_URLMODE_TRANSPARENT_PROXY) {
    char BIGSTK tempo[HTS_URLMAXSIZE * 2];
    const char *uri;
    int i;
    char *pos;

    /* Not only output: also fills fixed buffers below. */
    if (ps->sink.enabled) {
      if (!link_has_authority(afs->af.adr)) {
        sink_add(&ps->sink, "http://");
      } else {
        char *aut = strstr(afs->af.adr, "//");

        if (aut) {
          char tmp[256];

          tmp[0] = '\0';
          strncatbuff(tmp, afs->af.adr, (aut - afs->af.adr)); // scheme
          sink_add(&ps->sink, tmp);                           // Protocol
          sink_add(&ps->sink, "//");
        }
      }

      // filename is taken as URI (ex: "C:\My
      // Website\www.example.com\foo4242.html)
      uri = afs->save;

      // .. after stripping the path prefix (ex: "www.example.com\foo4242.html)
      if (strnotempty(StringBuff(opt->path_html_utf8))) {
        uri += StringLength(opt->path_html_utf8);
        for (; uri[0] == '/' || uri[0] == '\\'; uri++)
          ;
      }
      // and replacing all \ by / (ex: "www.example.com/foo4242.html)
      strcpybuff(tempo, uri);
      for (i = 0; tempo[i] != '\0'; i++) {
        if (tempo[i] == '\\') {
          tempo[i] = '/';
        }
      }

      clean_urls_link(opt, HTS_BUF(tempo));
      sink_add_url_htmlescaped(&ps->sink, tempo);

      // The query goes on its own, because the server sets its length.
      pos = strchr(afs->af.fil, '?');
      if (pos != NULL) {
        sink_add_url_htmlescaped(&ps->sink, pos);
      }
    }
    // last written + 1, before the ++ that follows
    ps->lastsaved = eadr - 1;
  } else if (opt->urlmode == HTS_URLMODE_RELATIVE) {
    char BIGSTK tempo[HTS_URLMAXSIZE * 2];

    tempo[0] = '\0';
    // compute the relative link

    if (lienrelatif(HTS_BUF(tempo), afs->save,
                    heap_relative_sav(opt, ptr, from_parent)) == 0) {
      clean_urls_link(opt, HTS_BUF(tempo));
      if (!ps->page.in_media) { // In media (such as real
                                // audio): don't patch
        /* Never escape high-chars (we don't know the
         * encoding!!) */
        inplace_escape_uri_utf(HTS_SIZED(tempo));

        // CSS url(): keep parens escaped
        if (lk->escape_parens)
          escape_url_parens(HTS_BUF(tempo));
      }
      hts_log_print(opt, LOG_DEBUG,
                    "relative link at %s build with %s and %s: %s",
                    adr_nologin(opt, afs->af.adr), afs->save,
                    heap_relative_sav(opt, ptr, from_parent), tempo);

      // an applet code link needs a codebase first
      if (lk->p_type == HTS_LINK_APPLET_CODE) {

        if (p_flush) {
          char BIGSTK tempo_pat[HTS_URLMAXSIZE * 2];

          tempo_pat[0] = '\0';
          {
            char *a = strrchr(tempo, '/');

            // Example: we converted code="x.y.z.foo.class" into
            // "x/y/z/foo.class" we have to do the contrary now
            if (add_class_dots_to_patch > 0) {
              while ((add_class_dots_to_patch > 0) && (a)) {
                *a = '.'; // convert "false" java / into .
                add_class_dots_to_patch--;
                a = strrchr(tempo, '/');
              }
              // if add_class_dots_to_patch, this is because there is a
              // problem!!
              if (add_class_dots_to_patch) {
                hts_log_print(
                    opt, LOG_WARNING,
                    "Error: can not rewind java path %s, check html code",
                    tempo);
              }
            }

            if (a) {
              char BIGSTK tempo2[HTS_URLMAXSIZE * 2];

              strcpybuff(tempo2, a + 1);
              strncatbuff(tempo_pat, tempo, a - tempo + 1); // path
              strcpybuff(tempo, tempo2);                    // file
            }
          }

          // write codebase="path"
          if (strnotempty(tempo_pat)) {
            sink_add(&ps->sink, "codebase=\"");
            sink_add_htmlescaped(&ps->sink, tempo_pat);
            sink_add(&ps->sink, "\" ");
          }

          /* The page picks this span's width, so it
             goes to the growable output. */
          if (p_flush > ps->lastsaved) {
            sink_add_n(&ps->sink,
                       hts_span_at(served_at(ps->served, r, ps->lastsaved),
                                   htssafe_strnlen_(
                                       ps->lastsaved,
                                       (size_t) (p_flush - ps->lastsaved))));
          }
        }
      }

      /* Not only output: also tags --single-file links. */
      if (ps->sink.enabled) {

        /* --single-file: tag the reference for the
           end-of-mirror pass. A fragment, so a mirror left
           marked by an interrupted run still browses. */
        /* A NULL tag reads as "a CSS or JS body", so a tag
           we cannot name must not reach the classifier. */
        const char sf_class =
            (opt->single_file && ps->page.sf_may_mark && !ps->page.in_media &&
             lk->p_type == HTS_LINK_PLAIN && !lk->p_searchMETAURL &&
             (sf_tag != NULL || sf_tagless_body))
                ? singlefile_ref_class(sf_tag, tag_attr_start, r->adr)
                : 0;
        const size_t sf_start = TypedArraySize(ps->sink.buf);

        // write the rewritten relative link
        // Note: escape all chars, even >127 (no UTF)
        sink_add_htmlescaped_full(&ps->sink, tempo);

        // Add query-string, for informational purpose only
        // Useless, because all parameters-pages are saved into different
        // targets
        if (opt->includequery) {
          char *a = strchr(lien, '?');

          if (a) {
            sink_add_url_htmlescaped(&ps->sink, a);
          }
        }

        /* Measure the appended bytes, because escaping
           can change the length. The query sits inside the
           span so inlining drops it. */
        if (sf_class != 0) {
          char sf_mark[SINGLEFILE_MARK_MAX];

          /* SINGLEFILE_MAX_SPAN is derived from these two
             buffers, so a resize must move it. */
          HTS_STATIC_ASSERT(sizeof(tempo) * HTS_HTMLESCAPE_FULL_MAXEXP +
                                    (HTS_URLMAXSIZE * 2) *
                                        HTS_HTMLESCAPE_MAXEXP <=
                                SINGLEFILE_MAX_SPAN,
                            sf_span_fits);

          sink_add(&ps->sink,
                   singlefile_mark(opt, HTS_BUF(sf_mark), sf_class,
                                   TypedArraySize(ps->sink.buf) - sf_start));
        }
      }
      // last written + 1, before the ++ that follows
      ps->lastsaved = eadr - 1;
    } else {
      hts_log_print(opt, warn_once_level(&ps->page.warned_relative),
                    "Error building relative link %s and %s", afs->save,
                    heap_relative_sav(opt, ptr, from_parent));
    }
  }
  *add_class_dots_to_patch_io = add_class_dots_to_patch;
  return eadr;
}

/* Add the captured link to the crawl's link table, robots.txt first when
   the host needs one. Blanks afs->af.adr when the link is too long, and
   stops the crawl when the table is full. Returns HTS_FALSE when recording
   fails, and the parse must then end. */
static hts_boolean
capture_record(parse_state *const ps, httrackp *const opt,
               htsmoduleStructExtended *const stre, hash_struct *const hash,
               const int numero_passe, const int ptr,
               const char *const codebase, const parse_link *const lk,
               lien_adrfilsave *const afs, const lien_adrfil *const former,
               const hts_fetch_meta *const link_fetch, const int forbidden_url,
               const int just_test_it, const int set_prio_to,
               const int meme_adresse) {
  /* Security check */
  if (strlen(afs->save) >= HTS_URLMAXSIZE) {
    /* a refused link is already reported */
    if (forbidden_url != 1)
      hts_link_refused(opt, ptr, afs->af.adr, afs->af.fil, HTS_REFUSAL_TOO_LONG,
                       NULL);
    afs->af.adr[0] = '\0';
    hts_log_print(opt, warn_once_level(&ps->page.warned_too_long),
                  "Link is too long: %s", afs->save);
  }

  /* -t: a refused link is still recorded, to be probed and never saved */
  if ((afs->af.adr[0] != '\0') && !link_role_is_base(lk->p_type) &&
      (forbidden_url != 1 || just_test_it)) {
    /* A front end's hts_addurl() can fill the cap after the
       gate above. Skip to keep room for the records below. */
    if (hts_maxlinks_no_room(opt)) {
      maxlinks_give_up(opt, stre->exit_xh_);
    } else { // room for it: record the link
      int pass_fix, dejafait = 0;

      // this link's priority
      if ((opt->getmode & HTS_GETMODE_HTML_FIRST) == 0) {
        pass_fix = 0;
      } else { // html first: non-html waits
        if (!ishtml(opt, afs->af.fil))
          pass_fix = 1; // lower priority, handled later
        else
          pass_fix = hts_max_int(0, numero_passe); // normal priority
      }

      /* If the file seems to be an html file, get depth-1 */

      // already recorded? keep the larger of the two depths
      {
        /* a probe has no save name and only meets other probes; the
           dispatch skips one whose URL the crawl fetches anyway */
        int i = just_test_it ? hash_read(hash, afs->af.adr, afs->af.fil,
                                         HASH_STRUCT_PROBE)
                             : hash_read(hash, afs->save, NULL, 0);

        if (i >= 0) {
          if ((opt->debug > 1) && (opt->log != NULL)) {
            if (strcmp(afs->af.adr, heap_at(opt, i)->adr) != 0 ||
                strcmp(afs->af.fil, heap_at(opt, i)->fil) != 0) {
              hts_log_print(
                  opt, LOG_DEBUG, "merging similar links %s%s and %s%s",
                  adr_nologin(opt, afs->af.adr), afs->af.fil,
                  adr_nologin(opt, heap_at(opt, i)->adr), heap_at(opt, i)->fil);
            }
          }
          heap_at(opt, i)->depth =
              hts_max_int(heap_at(opt, i)->depth, heap_at(opt, ptr)->depth - 1);
          dejafait = 1;
        }
      }

      // never recorded: create it
      if (!dejafait) {

        // record the host's robots.txt first
        if (!just_test_it) {
          if (!hts_starts_with_ci(afs->af.adr, "ftp://") &&
              !hts_starts_with_ci(afs->af.adr, "file://")) {
            if (opt->robots) {
              if (ishtml(opt, afs->af.fil) != 0 && // not for a lone file
                  !hts_record_robots_txt(opt, afs->af.adr, ptr, numero_passe))
                return HTS_FALSE;
            }
          }
        }

        // record the link
        if (just_test_it
                ? !hts_record_probe(opt, afs->af.adr, afs->af.fil)
                : !hts_record_link(opt, afs->af.adr, afs->af.fil, afs->save,
                                   former->adr, former->fil, codebase)) {
          return HTS_FALSE;
        }
        heap_top(opt)->fetch = *link_fetch;
        if ((meme_adresse) && (heap_at(opt, ptr)->premier != 0))
          heap_top(opt)->premier = heap_at(opt, ptr)->premier;
        else // else the new link starts its own chain
          heap_top(opt)->premier = heap_top_index(opt);

        heap_top(opt)->precedent = ptr;
        if (!set_prio_to)
          heap_top(opt)->depth = heap_at(opt, ptr)->depth - 1;
        else
          /* lowest priority (catch page) */
          heap_top(opt)->depth = hts_max_int(
              0, hts_min_int(heap_at(opt, ptr)->depth - 1, set_prio_to - 1));
        heap_top(opt)->pass2 = pass_fix;
        heap_top(opt)->retry = opt->retry;

        if (!just_test_it) {
          hts_log_print(opt, LOG_DEBUG, "OK, NOTE: %s%s -> %s",
                        adr_nologin(opt, heap_top(opt)->adr),
                        heap_top(opt)->fil, heap_top(opt)->sav);
        } else {
          hts_log_print(opt, LOG_DEBUG, "OK, TEST: %s%s",
                        adr_nologin(opt, heap_top(opt)->adr),
                        heap_top(opt)->fil);
        }

      } else { // if !dejafait
        hts_log_print(opt, LOG_DEBUG,
                      "link has already been recorded, cancelled: %s",
                      afs->save);
      }

    } // room for it
  } // if adr[0]!='\0'
  return HTS_TRUE;
}

/* Could `link` name a page to fetch: no scheme, or http, https or ftp? */
static hts_boolean link_may_be_fetched(hts_span link) {
  size_t i = 0;

  while (i < link.len &&
         (hts_isalnum((unsigned char) link.p[i]) || link.p[i] == '+' ||
          link.p[i] == '-' || link.p[i] == '.'))
    i++;
  if (i == 0 || i == link.len || link.p[i] != ':')
    return HTS_TRUE;
  return hts_span_starts_with_ci(link, hts_span_of("http:")) ||
         hts_span_starts_with_ci(link, hts_span_of("https:")) ||
         hts_span_starts_with_ci(link, hts_span_of("ftp:"));
}

/* Report a link dropped for its length, unless it is a base or script data. */
static void report_too_long(httrackp *opt, const parse_state *ps,
                            const parse_link *lk, int ptr, hts_span written) {
  if (!link_role_is_base(lk->p_type) &&
      (!ps->script.inscript || ps->script.incss) &&
      link_may_be_fetched(written))
    hts_events_refused_text(opt, ptr, written, HTS_REFUSAL_TOO_LONG);
}

/* What capture_link() asks its caller to do next. */
typedef enum {
  CAPTURE_LINK_DONE, // link handled or skipped
  CAPTURE_LINK_NEXT, // another srcset candidate follows
  CAPTURE_LINK_FAIL  // capture_record() failed, so abort the parse
} capture_link_status;

/* The address a "//" link takes its scheme from: the base that applies, when
   it names http or https, or else page_adr. */
static const char *link_scheme_origin(const htsmoduleStructExtended *stre,
                                      const hts_link_role p_type,
                                      const char *page_adr) {
  const char *const b = stre->base;

  // a base itself resolves against the page, as in a browser
  if (!link_role_is_base(p_type) &&
      (hts_starts_with_ci(b, "http:") || hts_starts_with_ci(b, "https:")))
    return b;
  return page_adr;
}

const char *hts_srcset_skip(const hts_span rest, const char quote,
                            const hts_boolean unquoted, const char **next) {
  const char *const endp = rest.p + rest.len;
  const char *q = rest.p;
  const char *desc_end;

  *next = NULL;
  /* the descriptor ends where the URL cut would, so a stray quote in an
     unquoted value never rescans the rest of the tag */
  while (q < endp && *q != '\0' && *q != ',' && *q != quote && *q != '<' &&
         *q != '>' && (unsigned char) *q >= 32 && !(unquoted && is_space(*q)))
    q++;
  desc_end = q;
  if (q < endp && *q == ',') {
    q++;
    while (q < endp && (*q == ',' || (!unquoted && is_realspace(*q))))
      q++; // empty candidates, and whitespace in a quoted value
    if (q < endp && *q != '\0' && *q != ',' && *q != quote && *q != '<' &&
        *q != '>' && (unsigned char) *q >= 32 && !is_realspace(*q))
      *next = q;
  }
  return desc_end;
}

/* Cut, resolve, rewrite and record the link at ps->html, given the scan
   state OK. Moves ps->html through SAUT, writes ps->sink, ps->lastsaved
   and ps->page, and updates *LINK_FETCH, *ADD_CLASS_DOTS_TO_PATCH and
   *P_FLUSH. Leaves the tag when the cut reaches its '>', and sets
   *stre->error_ when a callback refuses the link. */
static capture_link_status
capture_link(parse_state *const ps, const parse_link *const lk,
             httrackp *const opt, htsmoduleStruct *const str,
             htsmoduleStructExtended *const stre, htsblk *const r,
             struct_back *const sback, cache_back *const cache,
             hash_struct *const hash, const int numero_passe, const int ptr,
             const hts_boolean from_parent, const char *const codebase,
             const hts_buf catbuff, const script_automate *const saut, int ok,
             const char quote, const int quoteinscript, const int noquote,
             const char *const tag_attr_start, const char *const sf_tag,
             const int sf_tagless_body, hts_fetch_meta *const link_fetch,
             int *const add_class_dots_to_patch, const char **const p_flush) {
  /* whitespace ends a value without quotes, and its srcset list with it */
  const hts_boolean unquoted =
      (!noquote || ps->script.inscriptgen) && quote == '\0';
  const char *eadr = NULL; /* end of the URL */
  hts_boolean not_url = HTS_FALSE;
  hts_boolean gen_cut = HTS_FALSE; /* stopped at a write string's end */
  hts_boolean escaped_slash = HTS_FALSE; /* stopped at a script's \/ */
  hts_boolean too_long = HTS_FALSE;
  const char *origin = NULL; /* the address a link resolves against */

  /* srcset: skip leading commas, and whitespace in a quoted value, before
     each candidate; the skipped bytes flush verbatim below */
  if (lk->srcset_p) {
    while (ps->html < r->adr + r->size &&
           (*ps->html == ',' || (!unquoted && is_realspace(*ps->html))))
      hts_automate_increment(saut, 1);
  }
  eadr = ps->html;

  // ne pas flusher après code si on doit écrire le codebase avant!
  if (lk->p_type != HTS_LINK_APPLET_CODE && !link_role_is_base(lk->p_type)) {
    HT_add_adr;               // refresh
    ps->lastsaved = ps->html; // one past the last byte written
    // après on écrira soit les données initiales,
    // soir une URL/lien modifié!
  } else if (lk->p_type == HTS_LINK_APPLET_CODE)
    *p_flush = ps->html; // flush up to here afterwards

  if (ok != -1) { // continuer
    // découper le lien
    do {
      if (*eadr == '\0') // end of the parsed buffer
        ok = 0;
      // too long: HTS_URLMAXSIZE more is kept for the path
      if (eadr - ps->html > HTS_URLMAXSIZE) {
        ok = -1; // ne pas traiter ce lien
        too_long = HTS_TRUE;
      }

      /* A written value ends with its string. A quote the string never
         closes is a value built by later code: leave it as is. */
      if (ok > 0 && ps->script.inscriptgen &&
          eadr >= ps->script.scriptgen_end) {
        ok = quote != '\0' ? -1 : 0;
        gen_cut = HTS_TRUE;
      } else if (ok > 0) {
        if (quote == '\n' && *eadr == '\r' && ps->page.in_media != NULL &&
            strcmp(ps->page.in_media, "LNK") == 0)
          ok = 0;                   // a playlist line may end in CR
        else if (is_space(*eadr)) { // guillemets,CR, etc
          if ((*eadr == quote &&
               (!quoteinscript || *(eadr - 1) == '\\')) // end quote
              ||
              (noquote && (*eadr == '\"' || *eadr == '\'')) // end at any quote
              || (unquoted && is_realspace(*eadr))          // unquoted href
              || lk->srcset_p // whitespace ends a srcset candidate URL
              || (lk->meta_quote != '\0' &&
                  *eadr == lk->meta_quote)) // no closing quote to wait for, or
                                            // it is here
            ok = 0;
        } else if (lk->ending_p && (*eadr == lk->ending_p))
          ok = 0;
        else if (lk->entity_end != '\0' && *eadr == '&' &&
                 html_entity_quote(eadr, NULL) == lk->entity_end)
          ok = 0;
        else {
          switch (*eadr) {
          case '>':
            if (!quote) {
              if (!ps->script.inscript && !ps->page.in_media) {
                ps->tag.intag = 0; // no longer in a tag
                ps->tag.intag_start_valid = 0;
                ps->tag.intag_name = NULL;
              }
              ok = 0;
            }
            break;
            /*case '<': */
          case '#':
            /* a playlist link can start the buffer (#EXTM3U) */
            if (eadr == r->adr || *(eadr - 1) != '&') // &#40;
              ok = 0;
            break;
            // case '?': non!
          case '\\':
            if (ps->script.inscript) {
              ok = 0;
              escaped_slash = eadr[1] == '/' && eadr[2] != '>'; // not \/>
            }
            break;  // \" or \' ends it
          case '?': /*quote_adr=adr; */
            break;  // noter position query
          case ',':
            if (lk->srcset_p) {
              /* split only on a trailing comma; one inside the URL
                 (data: URI, CDN path) is kept, per the WHATWG algo */
              const char *const n = eadr + 1;

              if (n >= r->adr + r->size || is_space(*n) || *n == ',')
                ok = 0;
            }
            break;
          }
        }
      }
      eadr++;
    } while (ok == 1);

    if (too_long)
      report_too_long(opt, ps, lk, ptr, hts_span_at(ps->html, HTS_URLMAXSIZE));

    // a prefix of an escaped URL such as "https:\/\/host\/a.png": keep it
    if (escaped_slash)
      ok = -1;

    // Empty link detected
    if (eadr - ps->html <= 1) { // link empty
      ok = -1;                  // No
      // "#" would land before an unflushed base's name
      if (*ps->html != '#' && quote && !gen_cut && !escaped_slash &&
          !link_role_is_base(lk->p_type)) {
        sink_add(&ps->sink, "#"); // We add this for a <href="">
      }
    }
    // This is a dirty and horrible hack to avoid parsing an Adobe GoLive bogus
    // tag
    if (hts_starts_with_ci(ps->html, "(Empty Reference!)")) {
      ok = -1; // No
    }
    // a lazy-load placeholder or template is no URL: leave it as is
    const hts_span value =
        hts_span_at(ps->html, (size_t) (eadr - ps->html - 1));

    if (ok == 0 && lk->dataattr_p && data_attr_is_not_url(value)) {
      char *shown = malloct(value.len + 8);

      if (shown != NULL)
        hts_log_print(opt, LOG_DEBUG, "data attribute is no URL: %s",
                      text_excerpt(opt, hts_buf_at(shown, value.len + 8), value,
                                   value.len + 7));
      freet(shown);
      not_url = HTS_TRUE;
    }
  }

  if (ok == 0 && !not_url) { // test a link
    char BIGSTK lien[HTS_URLMAXSIZE * 2];
    int meme_adresse = 0; // 0 par défaut pour primary
    const hts_span written =
        hts_span_at(served_at(ps->served, r, ps->html), eadr - ps->html - 1);

    // an over-long link is left empty
    if (hts_buf_put_span(HTS_BUF_N(lien, HTS_URLMAXSIZE), written)) {
      while (hts_striplastchar(lien, ' ')) {
      }
    } else {
      report_too_long(opt, ps, lk, ptr, written);
    }

    // ------------------------------------------------------
    // Lien repéré et extrait
    if (strnotempty(lien) > 0) { // construction du lien
      lien_adrfilsave afs;
      int forbidden_url = -1; // lien non interdit (mais non autorisé..)
      int just_test_it = 0;   // mode de test des liens
      int set_prio_to = 0;    // pour capture de page isolée

      //
      afs.af.adr[0] = '\0';
      afs.af.fil[0] = '\0';
      afs.save[0] = '\0';
      //
      // 0: autorisé
      // 1: interdit (patcher tout de même adresse)

      hts_log_print(opt, LOG_DEBUG, "link detected in html (tag): %s",
                    url_nologin(opt, lien));

      // external check
      if (!RUN_CALLBACK1(opt, linkdetected, lien) ||
          !RUN_CALLBACK2(opt, linkdetected2, lien,
                         served_at(ps->served, r, ps->tag.intag_start))) {
        *stre->error_ = 1;
        hts_log_print(opt, LOG_ERROR, "Link %s refused by external wrapper",
                      url_nologin(opt, lien));
      }
      // purger espaces de début et fin, CR,LF résiduels
      // (IMG SRC="foo.<\n><\t>gif<\t>")
      {
        char *a = lien;
        size_t llen;

        // strip both ends of every C0 control or space, as a browser
        // does; encoding one there would 404 a link that fetched fine
        llen = (*a != '\0') ? strlen(a) : 0;
        while (llen > 0 && (unsigned char) lien[llen - 1] <= ' ') {
          a[--llen] = '\0';
        }
        // '\0' is <= ' ' too, and an all-control link ends up empty
        while (*a != '\0' && (unsigned char) *a <= ' ')
          a++;
        // strip cr, lf, tab inside URL, as a browser does; every
        // other control byte percent-encodes below
        llen = 0;
        while (*a) {
          if (!is_retorsep(*a)) {
            lien[llen++] = *a;
          }
          a++;
        }
        lien[llen] = '\0';
      }

      // commas are forbidden
      if (lk->archivetag_p) {
        if (strchr(lien, ',')) {
          *stre->error_ = 1;
          hts_log_print(opt, LOG_DEBUG, "link rejected (multiple-archive) %s",
                        url_nologin(opt, lien));
        }
      }

      if (decode_link_escapes(str, stre, HTS_BUF(lien), catbuff))
        report_too_long(opt, ps, lk, ptr, written);

      // convertir les éventuels \ en des / pour éviter des problèmes de
      // reconnaissance!
      {
        char *a;

        for (a = jump_identification(lien); *a != '\0' && *a != '?'; a++) {
          if (*a == '\\') {
            *a = '/';
          }
        }
      }

      // supprimer le(s) ./
      while ((lien[0] == '.') && (lien[1] == '/')) {
        char BIGSTK tempo[HTS_URLMAXSIZE * 2];

        strcpybuff(tempo, lien + /* ./ */ 2);
        strcpybuff(lien, tempo);
      }
      if (strnotempty(lien) == 0) // sauf si plus de nom de fichier
        strcpybuff(lien, "./");

      // APPLET CODE="mixer.MixerApplet.class" --> APPLET
      // CODE="mixer/MixerApplet.class" yes, this is dirty but I'm so lazzy..
      // and besides the java "code" convention is really a pain in html code
      if (lk->p_type == HTS_LINK_APPLET_CODE) {
        char *a = strrchr(lien, '.');

        *add_class_dots_to_patch = 0;
        if (a) {
          char *b;

          do {
            b = strchr(lien, '.');
            if ((b != a) && (b)) {
              (*add_class_dots_to_patch)++;
              *b = '/';
            }
          } while ((b != a) && (b));
        }
      }
      origin = heap_relative_adr(opt, ptr, from_parent);
      if (strncmp(lien, "//", 2) == 0)
        origin = link_scheme_origin(stre, lk->p_type, origin);
      // drop the scheme's default port from the authority
      hts_strip_default_port(HTS_BUF(lien), origin);
      // vérifier que l'on ne doit pas ajouter de .class
      if (!*stre->error_) {
        if (lk->add_class) {
          const char *const a = hts_path_ext_dot(lien, "/");

          if (a == NULL || !hts_streq_ci(a, ".class"))
            strcatbuff(lien, ".class");
        }
      }
      if (!*stre->error_ && resolve_link_base(str, stre, HTS_BUF(lien),
                                              lk->p_type, lk->p_xmlbase))
        report_too_long(opt, ps, lk, ptr, written);
      // transformer lien quelconque (http, relatif, etc) en une adresse
      // et un chemin+fichier (adr,fil)
      if (!*stre->error_) {
        int reponse;

        hts_log_print(
            opt, LOG_DEBUG, "build relative link %s with %s%s",
            url_nologin(opt, lien),
            adr_nologin(opt, heap_relative_adr(opt, ptr, from_parent)),
            heap_relative_fil(opt, ptr, from_parent));
        // the start page (ptr 0) holds the typed URLs, which may be local
        if ((reponse = (ptr == 0 ? ident_url_relatif_start : ident_url_relatif)(
                 lien, origin, heap_relative_fil(opt, ptr, from_parent),
                 &afs.af)) < 0) {
          afs.af.adr[0] = '\0'; // erreur
          if (reponse == HTS_URL_TOO_LONG) {
            report_too_long(opt, ps, lk, ptr, written);
          }
          if (reponse == HTS_URL_UNSUPPORTED) {
            hts_log_print(opt, LOG_WARNING,
                          "Link %s not caught (protocol not "
                          "supported by this build)",
                          url_nologin(opt, lien));
          } else {
            hts_log_print(
                opt, LOG_DEBUG, "ident_url_relatif failed for %s with %s%s",
                url_nologin(opt, lien),
                adr_nologin(opt, heap_relative_adr(opt, ptr, from_parent)),
                heap_relative_fil(opt, ptr, from_parent));
          }
        } else {
          hts_log_print(
              opt, LOG_DEBUG, "built relative link %s with %s%s -> %s%s",
              url_nologin(opt, lien),
              adr_nologin(opt, heap_relative_adr(opt, ptr, from_parent)),
              heap_relative_fil(opt, ptr, from_parent),
              adr_nologin(opt, afs.af.adr), afs.af.fil);
        }
      } else {
        hts_log_print(opt, LOG_DEBUG,
                      "link %s not build, error detected before",
                      url_nologin(opt, lien));
        afs.af.adr[0] = '\0';
      }

      // Le lien doit juste être réécrit, mais ne doit pas générer un lien
      // exemple: <FORM ACTION="url_cgi">
      if (lk->p_nocatch) {
        forbidden_url = 1; // interdire récupération du lien
        hts_log_print(opt, LOG_DEBUG, "link forced external at %s%s",
                      adr_nologin(opt, afs.af.adr), afs.af.fil);
      }
      // Tester si un lien doit être accepté ou refusé (wizard)
      // forbidden_url=1 : lien refusé
      // forbidden_url=0 : lien accepté
      if (!link_role_is_base(lk->p_type)) { // check the filters
        if (!lk->p_nocatch) {
          if (afs.af.adr[0] != '\0') {
            hts_log_print(opt, LOG_DEBUG, "wizard link test at %s%s..",
                          adr_nologin(opt, afs.af.adr), afs.af.fil);
            forbidden_url = hts_acceptlink(
                opt, ptr, afs.af.adr, afs.af.fil, ps->tag.intag_name,
                ps->tag.intag_name ? tag_attr_start : NULL, ps->script.css_file,
                &set_prio_to, &just_test_it);
            hts_log_print(opt, LOG_DEBUG, "result for wizard link test: %d",
                          forbidden_url);
            if (forbidden_url != 1 && !just_test_it &&
                hts_robots_refuse_unread(opt, sback, cache, ptr, numero_passe,
                                         afs.af.adr, afs.af.fil))
              forbidden_url = 1;
          }
        }
      }
      // calculer meme_adresse
      {
        const char *const host = jump_identification_const(afs.af.adr);

        // two empty hosts are not the same address
        meme_adresse =
            *host != '\0' &&
            hts_streq_ci(host, jump_identification_const(heap_adr(opt, ptr)));
      }

      // Début partie sauvegarde

      // ici on forme le nom du fichier à sauver, et on patche l'URL
      if (afs.af.adr[0] != '\0') {
        // heap_sav(opt, ptr): simplifier les ../ et autres joyeusetés
        int r_sv = 0;

        // En cas de moved, adresse première
        lien_adrfil former;

        //
        afs.save[0] = '\0';
        former.adr[0] = '\0';
        former.fil[0] = '\0';
        //

        // nom du chemin à sauver si on doit le calculer
        // note: url_savename peut décider de tester le lien si il le trouve
        // suspect, et modifier alors adr et fil
        // dans ce cas on aura une référence directe au lieu des traditionnels
        // moved en cascade (impossible à reproduire à priori en local, lorsque
        // des fichiers gif sont impliqués par exemple)
        if (!link_role_is_base(lk->p_type)) {
          if (forbidden_url != 1) {
            char BIGSTK last_adr[HTS_URLMAXSIZE * 2];

            /* Calc */
            last_adr[0] = '\0';
            strcpybuff(last_adr, afs.af.adr); // ancienne adresse
            r_sv = url_savename(&afs, &former, heap_at(opt, ptr)->adr,
                                heap_at(opt, ptr)->fil, opt, sback, cache, hash,
                                ptr, numero_passe, NULL);
            const hts_boolean host_moved =
                strcmp(jump_identification_const(last_adr),
                       jump_identification_const(afs.af.adr)) != 0;

            /* A redirect followed while naming may land on a refused URL. */
            if (host_moved || former.adr[0] != '\0') {
              if (ptr > 0 && afs.af.adr[0] != '\0') { // check the filters
                hts_log_print(opt, LOG_DEBUG,
                              "wizard moved link retest at %s%s..",
                              adr_nologin(opt, afs.af.adr), afs.af.fil);
                /* the probe already reported a refused redirect target */
                forbidden_url = (former.adr[0] != '\0' ? hts_acceptlink_quiet
                                                       : hts_acceptlink)(
                    opt, ptr, afs.af.adr, afs.af.fil, ps->tag.intag_name,
                    ps->tag.intag_name ? tag_attr_start : NULL,
                    ps->script.css_file, &set_prio_to, &just_test_it);
                hts_log_print(opt, LOG_DEBUG,
                              "result for wizard moved link retest: %d",
                              forbidden_url);
              }
            }
            if (host_moved) { // a same-host redirect keeps its chain root
              meme_adresse = 0;
            }
            /* a --control rule set while naming waited */
            if (forbidden_url != 1) {
              const char *const rule =
                  hts_control_refusing_rule(opt, afs.af.adr, afs.af.fil);

              if (rule != NULL) {
                hts_link_refused(opt, ptr, afs.af.adr, afs.af.fil,
                                 HTS_REFUSAL_FILTER, rule);
                forbidden_url = 1;
              }
            }
          } else {
            strcpybuff(afs.save, ""); // dummy
          }
        }
        /* A <base target> sends every link with no target to a
           frame we cannot tell. */
        if (ps->page.link_frame < 0)
          ps->page.link_frame =
              hts_fetch_has_base_target(r->adr)
                  ? HTS_FETCH_DEST_UNKNOWN
                  : hts_fetch_same_frame(heap_at(opt, ptr)->fetch.dest);
        {
          const parse_fetch_flags flags = {
              .redirect_stub = HTTP_IS_REDIRECT(r->statuscode),
              .meta_refresh = lk->p_searchMETAURL,
              .opaque =
                  ps->page.in_media != NULL || lk->p_type != HTS_LINK_PLAIN,
              .inscript = ps->script.inscript,
              .incss = ps->script.incss,
              .tagless_body = sf_tagless_body};

          parse_fetch_meta(opt, ptr, link_fetch, &flags, ps->page.link_frame,
                           &ps->page.fetch_tag, sf_tag, tag_attr_start,
                           afs.af.fil);
        }
        /* Naming followed redirects whose hops it does not keep. */
        if (former.adr[0] != '\0')
          link_fetch->dest = HTS_FETCH_DEST_UNKNOWN;
        // resolve unresolved type
        if (r_sv != -1 && !link_role_is_base(lk->p_type) &&
            forbidden_url == 0 && IS_DELAYED_EXT(afs.save)) {
          time_t t;

          // pas d'erreur, on continue
          r_sv = hts_wait_delayed(str, &afs, heap_at(opt, ptr)->adr,
                                  heap_at(opt, ptr)->fil, &former,
                                  &forbidden_url, link_fetch);

          /* User interaction, because hts_wait_delayed can be slow.. (3.43) */
          t = time(NULL);
          if (ps->page.user_interact_timestamp == 0 ||
              t - ps->page.user_interact_timestamp > 0) {
            ps->page.user_interact_timestamp = t;
            hts_mirror_process_user_interaction(str, stre);
          }
        }
        // record!
        if (r_sv != -1) { // pas d'erreur, on continue
          /* log */
          if ((opt->debug > 1) && (opt->log != NULL)) {
            if (forbidden_url != 1) {              // le lien va être chargé
              if (link_role_is_base(lk->p_type)) { // not a link to fetch
                hts_log_print(opt, LOG_DEBUG, "Code/Codebase: %s%s",
                              adr_nologin(opt, afs.af.adr), afs.af.fil);
              } else if ((opt->getmode & HTS_GETMODE_HTML_FIRST) == 0) {
                hts_log_print(opt, LOG_DEBUG, "Record: %s%s -> %s",
                              adr_nologin(opt, afs.af.adr), afs.af.fil,
                              afs.save);
              } else {
                if (!ishtml(opt, afs.af.fil))
                  hts_log_print(opt, LOG_DEBUG, "Record after: %s%s -> %s",
                                adr_nologin(opt, afs.af.adr), afs.af.fil,
                                afs.save);
                else
                  hts_log_print(opt, LOG_DEBUG, "Record: %s%s -> %s",
                                adr_nologin(opt, afs.af.adr), afs.af.fil,
                                afs.save);
              }
            } else
              hts_log_print(opt, LOG_DEBUG, "External: %s%s",
                            adr_nologin(opt, afs.af.adr), afs.af.fil);
          }
          /* FIN log */

          // sf_span_fits in capture_rewrite() needs this size
          HTS_STATIC_ASSERT(sizeof(lien) == HTS_URLMAXSIZE * 2, lien_size);
          eadr = capture_rewrite(
              ps, lk, opt, r, ptr, from_parent, &afs, forbidden_url, lien, eadr,
              add_class_dots_to_patch, quote, noquote, *p_flush, sf_tag,
              sf_tagless_body, tag_attr_start);

          /* a probe, too, waits for its host's robots.txt */
          if (just_test_it &&
              hts_robots_unread_forbids(opt, sback, cache, ptr, numero_passe,
                                        afs.af.adr, afs.af.fil))
            just_test_it = 0;
          if (!capture_record(ps, opt, stre, hash, numero_passe, ptr, codebase,
                              lk, &afs, &former, link_fetch, forbidden_url,
                              just_test_it, set_prio_to, meme_adresse)) {
            return CAPTURE_LINK_FAIL;
          }

        } // if adr[0]!='\0'

      } // if adr[0]!='\0'

    } // if strlen(lien)>0

  } // if ok==0

  assertf(eadr - ps->html >= 0); // Should not go back
  /* a start-list line is one URL, so never read its rest as another link */
  if (ptr == 0 && quote == '\n' && eadr > ps->html) {
    while (eadr < r->adr + r->size && eadr[-1] != '\n')
      eadr++;
  }
  if (eadr > ps->html) {
    hts_automate_increment(saut, (int) (eadr - 1 - ps->html));
  }

  /* srcset candidate loop: skip the descriptor and comma, then
     have the caller re-enter the capture for the next URL. */
  if (lk->srcset_p && ok == 0) {
    const char *next = NULL;

    hts_srcset_skip(hts_span_between(ps->html, r->adr + r->size), quote,
                    unquoted, &next);
    if (next != NULL) {
      hts_automate_increment(
          saut, (int) (next - ps->html)); // keep the automate in sync
      return CAPTURE_LINK_NEXT;
    }
  }
  return CAPTURE_LINK_DONE;
}

int htsparse(htsmoduleStruct * str, htsmoduleStructExtended * stre) {
  char catbuff[CATBUFF_SIZE];

  httrackp *const opt = (httrackp *) str->opt;
  struct_back *const sback = (struct_back *) str->sback;
  cache_back *const cache = (cache_back *) str->cache;
  const int numero_passe = str->numero_passe;
  const int ptr = *str->ptr_;
  htsblk *const r = stre->r_;
  hash_struct *const hash = stre->hash_;
  char *const codebase = stre->codebase;
  char *const base = stre->base;

  {
    char *cAddr = r->adr;
    int cSize = (int) r->size;
    int took;

    hts_log_print(opt, LOG_DEBUG, "engine: preprocess-html: %s%s",
                  adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
    took = RUN_CALLBACK4(opt, preprocess, &cAddr, &cSize, heap_adr(opt, ptr),
                         heap_fil(opt, ptr));
    if (took == 1 && cAddr != NULL) { // a plug-in answering no page keeps ours
      r->adr = cAddr;
      r->size = cSize;
    }
  }
  assertf(r->adr != NULL); // for the analyzer: the caller always holds a page
  if (RUN_CALLBACK4(opt, check_html, r->adr, (int) r->size, heap_adr(opt, ptr),
                    heap_fil(opt, ptr))) {
    FILE *fp = NULL; // file written locally
    hts_boolean sf_may_mark = HTS_FALSE;

    hts_log_print(opt, LOG_DEBUG, "scanning file %s%s (%s)..",
                  adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr),
                  heap_sav(opt, ptr));

    /* Hack to avoid NULL char problems with C syntax */
    /* Yes, some bogus HTML pages can embed null chars
    and therefore can not be properly handled if this hack is not done
    */
    if (r->adr != NULL) {
      size_t i;
      for(i = 0 ; i < (size_t) r->size ; i++) {
        if (r->adr[i] == '\0') {
          r->adr[i] = ' ';
        }
      }
      /* Only chance can put this run's secret in a fetched document. */
      if (opt->single_file) {
        sf_may_mark = singlefile_may_mark(opt, hts_blk_body(r));
      }
    }

    // link 0 lists the start URLs, logins included, and is not mirror content
    if (opt->kindex != HTS_KINDEX_OFF && ptr > 0) {
      if (index_keyword(hts_span_at(r->adr, (size_t) r->size), r->contenttype,
                        heap_sav(opt, ptr), StringBuff(opt->path_html_utf8))) {
        hts_log_print(opt, LOG_DEBUG, "indexing file..done");
      } else {
        hts_log_print(opt, LOG_DEBUG, "indexing file..error!");
      }
    }

    // Now, parsing
    if (!*stre->error_) {
      parse_state ps_store = {
          .html = r->adr,
          .tag = {.intag_start = r->adr},
          .script = {.inscript_state_pos = INSCRIPT_START,
                     .body = r->adr,
                     .body_end = r->adr,
                     .js_literals = HTS_TRUE},
          .page = {.link_frame = -1,
                   .sf_may_mark = sf_may_mark,
                   .back_add_stats = opt->state.back_add_stats}};
      parse_state *const ps = &ps_store;

      ps->sink.enabled = (opt->getmode & HTS_GETMODE_HTML) && ptr > 0;
      ps->sink.limit = hts_parse_sink_limit(r->size);
      ps->sink.inscript = &ps->script.inscript;
      ps->sink.inscript_tag = &ps->script.inscript_tag;
      ps->sink.inscriptgen = &ps->script.inscriptgen;
      ps->lastsaved = ps->html;

      const script_automate saut = {&ps->script.inscript,
                                    &ps->script.css_file,
                                    &ps->script.incss,
                                    &ps->script.js_literals,
                                    &ps->script.inscript_state_pos,
                                    &ps->script.substs,
                                    &ps->script.brackets,
                                    &ps->html,
                                    &ps->script.body};

      /* Primary list or URLs */
      if (ptr == 0) {
        ps->tag.intag = 1;
        ps->tag.intag_start_valid = 0;
        ps->tag.intag_name = NULL;
      }
      /* Check is the file is a .js file */
      else if ((is_javascript_mime(opt, r->contenttype, str->url_file) != 0) ||
               (compare_mime(opt, r->contenttype, str->url_file, "text/css") !=
                0)) { /* JavaScript js file */
        ps->script.inscript = 1;
        ps->script.incss =
            (compare_mime(opt, r->contenttype, str->url_file, "text/css") != 0);
        ps->script.css_file = ps->script.incss ? HTS_TRUE : HTS_FALSE;
        ps->script.inscript_locked = 1; /* Don't exit js space upon </script> */
        if (opt->parsedebug) {
          sink_add(&ps->sink, "<@@ inscript @@>");
        }
        ps->script.inscript_name = "script";
        ps->tag.intag = 1;             // as after a <script> tag
        ps->tag.intag_start_valid = 0; // yes: this is code, not a real tag
        hts_log_print(opt, LOG_DEBUG, "note: this file is a javascript file");
        // for javascript only
        if (is_javascript_mime(opt, r->contenttype, str->url_file) != 0) {
          // a script's links take the page's base, bar a module specifier
          if (heap_at(opt, ptr)->precedent != 0) {
            ps->page.parent_relative = 1;
          }
        }
      }
      /* Or a real audio */
      else if (compare_mime(opt, r->contenttype, str->url_file,
                            "audio/x-pn-realaudio") !=
               0) { /* realaudio link file */
        ps->script.inscript = ps->tag.intag = 0;
        ps->script.inscript_name = "media";
        ps->tag.intag_start_valid = 0;
        ps->page.in_media = "LNK"; // real media! -> links
      }
      /* Or a m3u playlist */
      else if (is_playlist_mime(opt, r->contenttype, str->url_file) != 0) {
        ps->script.inscript = ps->tag.intag = 0;
        ps->script.inscript_name = "media";
        ps->tag.intag_start_valid = 0;
        ps->page.in_media = "LNK"; // m3u! -> links
      } else if (compare_mime(opt, r->contenttype, str->url_file,
                              "application/x-authorware-map") !=
                 0) { /* macromedia aam file */
        ps->script.inscript = ps->tag.intag = 0;
        ps->script.inscript_name = "media";
        ps->tag.intag_start_valid = 0;
        ps->page.in_media = "AAM"; // aam
      }

      // Hack to prevent any problems with ram files of other files
      *(r->adr + r->size) = '\0';

      // bytes of ISO-2022-JP characters are text, never markup
      {
        hts_boolean oom;

        ps->served = iso2022jp_hide_text(r, &oom);
        if (oom) { // give up on the page, like a sink that cannot grow
          ps->sink.oom = HTS_TRUE;
          ps->html = r->adr + r->size;
        }
      }

      // ------------------------------------------------------------
      // analyser ce qu'il y a en mémoire (fichier html)
      // on scanne les balises
      // ------------------------------------------------------------
      opt->state._hts_in_html_done = 0; // 0% scannés
      opt->state._hts_in_html_parsing = 1;      // flag pour indiquer un parsing

      const int parent_relative = ps->page.parent_relative;

      base[0] = '\0'; // clear base href
      while (ps->html - r->adr < r->size) {
        parse_link lk; // p_type..add_class are set when a tag body is entered
        lk.p = 0;
        lk.valid_p = 0;
        lk.module_base = 0;
        lk.ending_p = '\0';
        lk.meta_quote = '\0';
        lk.escape_parens = HTS_FALSE;
        lk.entity_end = '\0';
        lk.archivetag_p = 0;
        lk.srcset_p = 0;
        lk.dataattr_p = 0;
        lk.unquoted_script = 0;
        INSCRIPT inscript_state_pos_prev = ps->script.inscript_state_pos;

        *stre->error_ = 0;
        // I1: a comment byte is in no tag, script or media
        assertf(!ps->script.incomment ||
                (!ps->tag.intag && !ps->script.inscript &&
                 !ps->script.inscript_tag && !ps->page.in_media));

        // inline pre-test: the out-of-line helper would run on every byte
        if (!*stre->makeindex_done_ && !ps->page.detect_title &&
            (opt->makeindex || heap_at(opt, ptr)->depth < opt->depth))
          makeindex_add_page(str, stre, ps->html, ps->served,
                             &ps->page.detect_title, ps->page.in_media);

        /* Parse */
        if ((*ps->html == '<')         /* No starting tag */
            && !in_quoted_value(ps)    /* Not in title="<b>" */
            && (!ps->script.inscript)  /* Not in (java)script */
            && (!ps->script.incomment) /* Not in comment (<!--) */
            && (!ps->page.in_media)    /* Not in media */
        ) {
          parse_tag_open(ps, opt, r, ptr, codebase);
        } else if ((*ps->html == '>') /* ending tag */
                   &&
                   ((!ps->script.inscript && !ps->page.in_media) ||
                    (ps->script.inscript_tag)) /* and in tag (or in script) */
                   /* a quoted value or handler holds '>' */
                   && !in_quoted_value(ps) && !handler_holds_gt(ps)) {
          parse_tag_close(ps, opt, r);
        } else if (ps->tag.intag || ps->script.inscript ||
                   ps->page.in_media) { // in a tag, script or media body
          lk.p_type = HTS_LINK_PLAIN;
          lk.p_xmlbase = HTS_FALSE;
          lk.p_nocatch = 0;
          lk.p_searchMETAURL = 0;
          lk.add_class = 0;
          int add_class_dots_to_patch = 0;      // number of '.' in code="x.y.z<realname>"
          const char *p_flush = NULL;

          // a quoted value ends only at its own quote, as in a browser, but a
          // string in a script is no value
          if ((*ps->html == '"' || *ps->html == '\'') && ps->tag.intag &&
              !ps->script.inscript && !in_quoted_value(ps) &&
              quote_opens_value(ps))
            ps->tag.quoted_value_end =
                attr_value_end(ps->html + 1, *ps->html, HTS_FALSE, r);

          // ------------------------------------------------------------
          // link and script detection
          // ------------------------------------------------------------
          if (((hts_isalpha((unsigned char) *ps->html)) || (*ps->html == '/') ||
               (ps->script.inscript) || (ps->page.in_media) ||
               (ps->script.inscriptgen))) { // else nothing to test

            /* leave a handler or javascript: URL at its end, as in
               <a href="javascript:()" action="foo"> */
            if (ps->script.inscript_tag && handler_ends_here(ps)) {
              ps->script.inscript_tag = ps->script.inscript = 0;
              ps->script.inscriptgen = 0;
              script_state_reset(ps, ps->html);
              ps->script.incomment = 0;
              if (opt->parsedebug) {
                sink_add(&ps->sink, "<@@ /inscript @@>");
              }
            }

            /* automate */
            hts_automate_lookup(&saut);

            // Note:
            // Certaines pages ne respectent pas le html
            // notamment les guillements ne sont pas fixés
            // Nous sommes dans un tag, donc on peut faire un test plus
            // large pour pouvoi prendre en compte ces particularités

            // à vérifier: ACTION, CODEBASE, VRML

            if (ps->page.in_media) {
              detect_media(ps, &lk, opt, r);
            } else if (ptr > 0) { /* not the primary page 0 */
              if (ps->script.inscript) {
                detect_js_write(ps, opt, r);
              }
              // in a tag outside a script, or in HTML a script writes
              if ((ps->tag.intag && (!ps->script.inscript)) ||
                  ps->script.inscriptgen) {
                detect_tag_attr(ps, &lk, opt, str, r);
              } else if (ps->script.inscript) {
                detect_script(ps, &lk, opt, r);
              }

            } else {            // ptr == 0
              lk.valid_p = 1;   // Valid even if p==0
              while ((ps->html[lk.p] == '\r') || (ps->html[lk.p] == '\n'))
                lk.p++;
              lk.ending_p = '\r';
            }

          } else if (hts_isspace((unsigned char) *ps->html)) {
            // attribute in tag (for dirty parsing)
            ps->tag.intag_startattr = ps->html + 1;
          }

          if (opt->parseall && (opt->parsejava & HTSPARSE_NO_AGGRESSIVE) == 0 &&
              (ptr > 0) && (!ps->page.in_media)) {
            if (!is_realspace(*ps->html))
              parse_dirty_scan(ps, &lk, opt, r, inscript_state_pos_prev);
          }

          // ------------------------------------------------------------
          // p!=0 : on a repéré un éventuel lien
          // ------------------------------------------------------------
          //
          if ((lk.p > 0) || (lk.valid_p)) { // on a repéré un lien
            // a module specifier takes the script's own base even in a .js
            const hts_boolean from_parent = parent_relative && !lk.module_base;

            int ok = 1;
            char quote = '\0';
            int quoteinscript = 0;
            int noquote = 0;
            const char *tag_attr_start = ps->html;
            /* Save the tag for --single-file now, because the value scan
               below clears intag on an unquoted value ending at '>'. */
            const char *const sf_tag =
                ps->tag.intag_start_valid ? ps->tag.intag_name : NULL;
            const int sf_tagless_body = ps->script.inscript_locked;
            hts_fetch_meta link_fetch = {0};

            /* Past the cap nothing fetches links, so write them external. */
            if (hts_maxlinks_no_room(opt)) {
              lk.p_nocatch = 1;
              maxlinks_give_up(opt, stre->exit_xh_);
            }
            // si nofollow ou un stop a été déclenché, réécrire tous les liens en externe
            /* an update keeps following, so the cache keeps its data */
            if ((ps->page.nofollow) ||
                (hts_load_acquire_int(&opt->state.stop) && !opt->is_update))
              lk.p_nocatch = 1;

            // écrire codebase avant, flusher avant code
            if (lk.p_type == HTS_LINK_APPLET_CODE ||
                lk.p_type == HTS_LINK_CODEBASE) {
              HT_add_adr;       // refresh
              ps->lastsaved = ps->html; // one past the last byte written
            }
            // sauter espaces
            hts_automate_increment(&saut, lk.p);
            while ((is_space(*ps->html) ||
                    (ps->script.inscriptgen && ps->html[0] == '\\' &&
                     is_space(ps->html[1]))) &&
                   quote == '\0') {
              if (!quote)
                if ((*ps->html == '\"') || (*ps->html == '\'')) {
                  quote = *ps->html; // the closing quote to wait for
                  if (ps->script.inscriptgen && *(ps->html - 1) == '\\') {
                    quoteinscript = 1;  /* will wait for \" */
                  }
                }
              // puis quitter
              // html++;    // sauter les espaces, "" et cie
              hts_automate_increment(&saut, 1);
            }

            /* Stop at \n (LF) if primary links or link lists */
            if (ptr == 0 ||
                (ps->page.in_media && strcmp(ps->page.in_media, "LNK") == 0))
              quote = '\n';
            /* s'arrêter que ce soit un ' ou un " : pour document.write('<img src="foo'+a); par exemple! */
            else if (ps->script.inscript && !lk.unquoted_script)
              noquote = 1;

            // skip an escaped quote ahead of the value, unless it closes it
            if (ps->script.inscript) { // inside obj.write("..
              if (*ps->html == '\\') {
                if ((*(ps->html + 1) == '\'' || *(ps->html + 1) == '"') &&
                    *(ps->html + 1) != quote) {
                  hts_automate_increment(&saut, 2);
                }
              }
            }
            // sauter content="1;URL=http://..
            if (lk.p_searchMETAURL) {
              int l = 0;

              // URL= must be in the content= value, not in a later tag
              while ((ps->html + l + 4 <= ps->tag.meta_refresh_end) &&
                     !hts_starts_with_ci(ps->html + l, "URL=") && (l < 128))
                l++;
              if (ps->html + l + 4 > ps->tag.meta_refresh_end ||
                  !hts_starts_with_ci(ps->html + l, "URL="))
                ok = -1;
              else
                ps->html += (l + 4);
              // URL='a.html': the quotes are not part of the URL
              if (ok != -1 && (*ps->html == '\'' || *ps->html == '"') &&
                  *ps->html != quote)
                lk.meta_quote = *ps->html++;
            }

            /* parse javascript:document.location=.. as code, not as a link */
            if (ok != -1) {
              // not inside a script, where document.write may hold it
              if (hts_starts_with_ci(ps->html, "javascript:") &&
                  !ps->script.inscript) {
                ok = -1;
                /* now inside JavaScript code */
                ps->script.inscript_name = "";
                /* A javascript: URL is JavaScript, whatever an earlier
                   <style> left in incss. */
                ps->script.incss = 0;
                ps->script.inscript_tag = ps->script.inscript = 1;
                script_state_reset(ps, ps->html);
                /* the quote that ends it */
                ps->script.inscript_tag_lastc = quote;
                ps->script.handler_value_end =
                    handler_end_at(ps->html, quote, r);
                ps->script.js_literals =
                    handler_is_plain_js(ps->html, ps->script.handler_value_end);
                ps->script.brackets.entities = HTS_TRUE;
                if (opt->parsedebug) {
                  sink_add(&ps->sink, "<@@ inscript @@>");
                }
              }
            }

          srcset_next:
            switch (capture_link(
                ps, &lk, opt, str, stre, r, sback, cache, hash, numero_passe,
                ptr, from_parent, codebase, HTS_BUF(catbuff), &saut, ok, quote,
                quoteinscript, noquote, tag_attr_start, sf_tag, sf_tagless_body,
                &link_fetch, &add_class_dots_to_patch, &p_flush)) {
            case CAPTURE_LINK_NEXT:
              ok = 1;
              goto srcset_next;
            case CAPTURE_LINK_FAIL:
              iso2022jp_show_text(r, &ps->served);
              TypedArrayFree(ps->sink.buf);
              TypedArrayFree(ps->script.substs);
              TypedArrayFree(ps->script.brackets.open);
              return -1;
            case CAPTURE_LINK_DONE:
              break;
            }

            /* We skipped bytes and skip the " : reset state */

 } // if (p)

        } // si '<' ou '>'

        parse_advance(ps, r, ptr);
        parse_flush(ps, r);
        if (!parse_poll(ps, opt, sback, cache, stre, r, ptr, numero_passe)) {
          iso2022jp_show_text(r, &ps->served);
          TypedArrayFree(ps->sink.buf);
          TypedArrayFree(ps->script.substs);
          TypedArrayFree(ps->script.brackets.open);
          return -1; // user exit
        }
      }
      iso2022jp_show_text(r, &ps->served);

      // </html> but no <head>, <body> or <meta>: one footer at the very end
      if (ps->page.emited_footer == 0 && ps->page.bare_html_end &&
          !ps->tag.intag && (opt->getmode & HTS_GETMODE_HTML) &&
          is_html_mime_type(r->contenttype)) {
        ps->page.emited_footer = 2; // no charset meta this late
        parse_emit_footer(ps, opt, r, ptr);
      }

      opt->state._hts_in_html_parsing = 0;      // flag
      opt->state._hts_cancel = 0;       // pas de cancel

      if (ps->sink.enabled) {
        if (ps->sink.capped) {
          hts_log_print(opt, LOG_WARNING,
                        "Rewritten copy of %s%s passed " LLintP
                        " bytes, saved truncated",
                        adr_nologin(opt, heap_adr(opt, ptr)),
                        heap_fil(opt, ptr), (LLint) ps->sink.limit);
          ps->sink.capped = HTS_FALSE; // check the callback reply afresh
        }
        if (!ps->sink.oom) {
          char *cAddr = TypedArrayElts(ps->sink.buf);
          int cSize = (int) TypedArraySize(ps->sink.buf);

          hts_log_print(opt, LOG_DEBUG, "engine: postprocess-html: %s%s",
                        adr_nologin(opt, heap_adr(opt, ptr)),
                        heap_fil(opt, ptr));
          if (RUN_CALLBACK4(opt, postprocess, &cAddr, &cSize,
                            heap_adr(opt, ptr), heap_fil(opt, ptr)) == 1) {
            hts_log_print(opt, LOG_DEBUG,
              "engine: postprocess-html: callback modified data, applying %d bytes", cSize);
            /* A reply inside sink.buf was edited in place. Move it down, since
               an append onto itself can move the buffer under cAddr. */
            if (!hts_postprocess_reply_ok(cAddr, cSize,
                                          TypedArrayElts(ps->sink.buf),
                                          TypedArraySize(ps->sink.buf),
                                          TypedArrayCapa(ps->sink.buf))) {
              hts_log_print(opt, LOG_ERROR,
                            "engine: postprocess-html: callback returned %d "
                            "bytes for %s%s, page skipped",
                            cSize, adr_nologin(opt, heap_adr(opt, ptr)),
                            heap_fil(opt, ptr));
              sink_set_size(&ps->sink, 0);
              *stre->error_ = 1;
            } else {
              if ((size_t) cSize > ps->sink.limit) {
                hts_log_print(opt, LOG_WARNING,
                              "engine: postprocess-html: callback returned %d "
                              "bytes for %s%s, saved truncated",
                              cSize, adr_nologin(opt, heap_adr(opt, ptr)),
                              heap_fil(opt, ptr));
                cSize = (int) ps->sink.limit;
              }
              if (hts_postprocess_reply_inplace(cAddr,
                                                TypedArrayElts(ps->sink.buf),
                                                TypedArrayCapa(ps->sink.buf))) {
                memmove(TypedArrayElts(ps->sink.buf), cAddr, (size_t) cSize);
                sink_set_size(&ps->sink, (size_t) cSize);
              } else {
                sink_set_size(&ps->sink, 0);
                sink_add_n(&ps->sink, hts_span_at(cAddr, (size_t) cSize));
              }
            }
          }
        }

        /* Flush and save to disk */
        if (ps->sink.oom) {
          hts_log_print(
              opt, LOG_ERROR, "Not enough memory to rewrite %s%s, page skipped",
              adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
          *stre->error_ = 1;
        } else if (TypedArraySize(ps->sink.buf) != 0) {
          hts_finish_html_file(opt, cache, r, &fp,
                               hts_span_at(TypedArrayElts(ps->sink.buf),
                                           TypedArraySize(ps->sink.buf)),
                               heap_adr(opt, ptr), heap_fil(opt, ptr),
                               heap_sav(opt, ptr));
        }
      }
      /* outside the write: mimehtml appends whatever the output mode is */
      TypedArrayFree(ps->sink.buf);
      TypedArrayFree(ps->script.substs);
      TypedArrayFree(ps->script.brackets.open);
      //
      //
      //
    } // if !error

  } // analyse OK

  return 0;
}

/* Contract in htsparse.h. */
hts_boolean hts_postprocess_reply_inplace(const char *html, const char *buffer,
                                          size_t capa) {
  /* through uintptr_t: comparing pointers into unrelated objects is not
     defined, and the callback's buffer is one */
  const uintptr_t at = (uintptr_t) html, base = (uintptr_t) buffer;

  return buffer != NULL && at >= base && at - base < capa;
}

/* Contract in htsparse.h. */
hts_boolean hts_postprocess_reply_ok(const char *html, int len,
                                     const char *buffer, size_t size,
                                     size_t capa) {
  if (len < 0 || html == NULL)
    return HTS_FALSE;
  if (hts_postprocess_reply_inplace(html, buffer, capa)) {
    const size_t at = (size_t) (html - buffer);

    return at <= size && (size_t) len <= size - at;
  }
  return HTS_TRUE;
}

/* Contract in htsparse.h. */
hts_boolean hts_redirect_same_file(httrackp *opt, hash_struct *hash,
                                   const char *cur_adr, const char *cur_fil,
                                   const char *cur_sav, const char *moved_adr,
                                   const char *moved_fil) {
  lien_adrfilsave BIGSTK cur, moved;

  if (!opt->clean_urls)
    return hts_redirect_same_savefile(opt, cur_adr, cur_fil, moved_adr,
                                      moved_fil);
  memset(&cur, 0, sizeof(cur));
  memset(&moved, 0, sizeof(moved));
  strcpybuff(cur.af.adr, cur_adr);
  strcpybuff(cur.af.fil, cur_fil);
  strcpybuff(moved.af.adr, moved_adr);
  strcpybuff(moved.af.fil, moved_fil);
  /* a placeholder is no name yet */
  if (strnotempty(cur_sav) && !IS_DELAYED_EXT(cur_sav))
    strcpybuff(cur.save, cur_sav);
  else if (!url_savename_page(&cur, opt, hash))
    return HTS_FALSE;
  if (!url_savename_page(&moved, opt, hash))
    return HTS_FALSE;
  return strcmp(cur.save, moved.save) == 0;
}

/* Mirror the savename to tell whether a redirect saves to the same file (#159);
 * contract in htsparse.h. */
hts_boolean hts_redirect_same_savefile(httrackp *opt, const char *cur_adr,
                                       const char *cur_fil,
                                       const char *moved_adr,
                                       const char *moved_fil) {
  const int norm_slash = opt->urlhack && !opt->no_slash_dedup;
  const int norm_query = opt->urlhack && !opt->no_query_dedup;
  char BIGSTK n_fil[HTS_URLMAXSIZE * 2], pn_fil[HTS_URLMAXSIZE * 2];

  if (hts_strcasecmp(jump_identification_const(moved_adr),
                     jump_identification_const(cur_adr)) != 0)
    return HTS_FALSE;
  fil_normalized_filtered_ex(moved_fil, n_fil, NULL, norm_slash, norm_query);
  fil_normalized_filtered_ex(cur_fil, pn_fil, NULL, norm_slash, norm_query);
  return hts_strcasecmp(n_fil, pn_fil) == 0;
}
