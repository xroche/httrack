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
#include "htsshared.h"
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
#include "htsengine.h"

/* Room a later stage still needs inside lien[]: a scheme it may prepend
   ("http://") plus a ".class" it may append, and the NUL. */
#define HTS_LINK_TAIL_ROOM 16

/* Bytes of a character reference html_ref_decode1 reads, with its NUL. */
#define HTML_REF_MAX 64

/** Append bytes to the output buffer up to the pointer 'html'. **/
#define HT_add_adr                                                             \
  do {                                                                         \
    if (ps->sink.enabled && ps->html != ps->lastsaved) {                       \
      sink_add_page(ps, r, ps->lastsaved, ps->html);                           \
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

/* The kind of an open ( { or ternary ?. */
typedef enum js_bracket {
  JS_BR_NONE,    /* no bracket */
  JS_BR_TERNARY, /* the ? of a ternary */
  JS_BR_PAREN,   /* a ( other than JS_BR_STMT */
  JS_BR_STMT,    /* the ( of if, while, for or with */
  JS_BR_BLOCK,   /* a block { */
  JS_BR_OBJECT   /* an object { or the code of a ${ */
} js_bracket;

/* "open" holds the brackets still open, "closed" the last ) or } closed, and
   "colon" the kind of a { after the last ':', which is a block after a label
   or a case. */
typedef struct {
  TypedArray(js_bracket) open;
  js_bracket closed;
  js_bracket colon;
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

/* Empty "b" for a new body, keeping its allocation. */
static void script_brackets_reset(script_brackets *const b,
                                  const hts_boolean entities) {
  TypedArraySize(b->open) = 0;
  b->closed = JS_BR_NONE;
  b->colon = JS_BR_OBJECT;
  b->last = NULL;
  b->before_word = NULL;
  b->scanned = NULL;
  b->line_start = HTS_TRUE;
  b->html_comment = HTS_FALSE;
  b->division = HTS_FALSE;
  b->entities = entities;
}

/* Holds the script, style and comment state of a parse. */
typedef struct {
  int incomment;                /* inside <!-- */
  const char *comment_close;    /* cached end of comment at or after html */
  hts_boolean comment_unclosed; /* no end of comment left in the page */
  int inscript;                 /* inside a script or style body */
  int incss;                    /* CSS lets url(x) go unquoted */
  int inscript_locked;         /* a .js or .css file: </script> does not exit */
  INSCRIPT inscript_state_pos; /* automaton state */
  script_substs substs;        /* the ${...} still open */
  script_brackets brackets;    /* the ( { and ? still open */
  hts_boolean js_literals;     /* is the body JavaScript? */
  const char *body;            /* where the script body begins */
  const char *inscript_name;   /* the tag that opened the script */
  const char *body_end; /* '<' ending the last body, page end, or page start */
  int inscript_tag;     /* inside an event handler such as onLoad="..." */
  const char *handler_value_end; /* where that value ends */
  /* the quote entity being read, as in &quot;, and the quote it stands for */
  const char *entity_start;
  const char *entity_last;
  char entity_quote;
  int inscriptgen;           /* inside generated HTML, as in obj.write("...") */
  const char *scriptgen_end; /* the closing quote of that string */
  hts_boolean css_file;      /* the whole document is a stylesheet */
  hts_boolean template_body; /* a script not JavaScript: its tags are markup */
  const char *cdata_seen;    /* an XML body is scanned for CDATA up to here */
  hts_boolean in_cdata;      /* and is inside a CDATA section there */
  hts_boolean link_decodes;  /* the link being cut decodes references */
} parse_script;

/* The automaton helpers read the script state and move the parse cursor. */
typedef struct {
  parse_script *s;
  const char **html;
  hts_needs_server *needs; /* the run's counts, or NULL */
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
                                        script_brackets *b, js_bracket closed);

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

/* Decode the character reference at the start of "v" into "out", in
   "charset" (NULL for UTF-8), as hts_unescapeEntities does, &#X included. It
   ends at its ';', or with "bare" at the end of "v". Returns the bytes read, or
   0 when "v" holds no reference. "out" holds at least HTML_REF_MAX bytes. */
static size_t html_ref_decode1(const hts_span v, const hts_boolean bare,
                               const char *charset, hts_buf out) {
  char ref[HTML_REF_MAX];
  size_t n;

  assertf(out.size >= sizeof(ref));
  if (v.len == 0 || v.p[0] != '&')
    return 0;
  for (n = 1; n < v.len && v.p[n] != ';'; n++) {
    if (v.p[n] == '&')
      return 0;
  }
  // room for the ';' and the NUL
  if ((n == v.len && !bare) || n > sizeof(ref) - 2)
    return 0;
  memcpy(ref, v.p, n);
  ref[n] = ';';
  ref[n + 1] = '\0';
  if (n > 2 && ref[1] == '#' && ref[2] == 'X')
    ref[2] = 'x';
  // the decoder ends a numeric reference at its last digit, ';' or not
  if (n > 1 && ref[1] == '#') {
    const int hex = n > 2 && ref[2] == 'x';
    size_t k;

    for (k = hex ? 3 : 2; k < n; k++) {
      if (!(hex ? hts_isxdigit((unsigned char) ref[k])
                : hts_isdigit((unsigned char) ref[k])))
        return 0;
    }
  }
  if (hts_unescapeEntitiesWithCharset(
          ref, out, charset != NULL ? charset : "UTF-8") != 0 ||
      strcmp(ref, out.p) == 0)
    return 0;
  return n < v.len ? n + 1 : n;
}

/* The ASCII byte the reference at "v" decodes to, or '\0'. Sets "*len",
   unless NULL, to the bytes read as html_ref_decode1 does. */
static char html_ref_char(const hts_span v, const hts_boolean bare,
                          size_t *len) {
  char out[HTML_REF_MAX];
  const size_t n = html_ref_decode1(v, bare, NULL, HTS_BUF(out));

  if (len != NULL)
    *len = n;
  return n != 0 && (unsigned char) out[0] < 0x80 ? out[0] : '\0';
}

/* Does the reference at "s" decode to '#', as hts_unescapeEntities reads it?
   A numeric one ends at its last digit, ';' or not. */
static hts_boolean html_ref_is_hash(const char *s) {
  if (s[0] == '&' && s[1] == '#') {
    const hts_boolean hex = s[2] == 'x' || s[2] == 'X';
    const char *d = s + (hex ? 3 : 2);

    while (*d == '0')
      d++;
    if (hex)
      return d[0] == '2' && d[1] == '3' && !hts_isxdigit((unsigned char) d[2]);
    return d[0] == '3' && d[1] == '5' && !hts_isdigit((unsigned char) d[2]);
  }
  return html_ref_char(hts_span_at(s, strnlen(s, HTML_REF_MAX)), HTS_FALSE,
                       NULL) == '#';
}

/* Return the automaton's next state from "pos" on byte "c". */
static INSCRIPT inscript_next(const INSCRIPT pos, const unsigned char c) {
  const int next = inscript_table[pos][c] != INSCRIPT_DEFAULT
                       ? inscript_table[pos][c]
                       : inscript_table[pos][INSCRIPT_ANY_CHAR];

  assertf(next > INSCRIPT_DEFAULT && next < INSCRIPT_NSTATES);
  return (INSCRIPT) next;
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

    if (c == '&' && i >= ref_end) {
      size_t len;

      if (html_ref_char(hts_span_at(v.p + i, v.len - i), HTS_FALSE, &len) ==
          '#')
        break;
      ref_end = i + len;
    }
    // the browser never sends the fragment
    if (c == '#' && i >= ref_end)
      break;
    pos = inscript_next(pos, c);
    if (pos == INSCRIPT_START)
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* The quote an HTML entity at "s" stands for, or '\0'. Sets "*len", unless
   NULL, to the entity's length when it is one. */
static char html_entity_quote(const char *s, int *len) {
  size_t n;
  const char c = *s == '&'
                     ? html_ref_char(hts_span_at(s, strnlen(s, HTML_REF_MAX)),
                                     HTS_FALSE, &n)
                     : '\0';

  if (c != '"' && c != '\'')
    return '\0';
  if (len != NULL)
    *len = (int) n;
  return c;
}

static hts_boolean js_quote_opens_fetch(const char *quote, const char *body);

/* Feed the current *html byte to the automaton. No-op outside a script body. */
static void hts_automate_lookup(const script_automate *aut) {
  if (aut->s->inscript) {
    unsigned char c = (unsigned char) **aut->html;
    INSCRIPT from = aut->s->inscript_state_pos;
    int next;
    script_brackets *const b = &aut->s->brackets;
    const hts_boolean js = aut->s->js_literals && !aut->s->incss;
    /* LF, CR, and the last byte of U+2028 or U+2029 end a line */
    const hts_boolean eol =
        c == '\n' || c == '\r' ||
        ((c == 0xA8 || c == 0xA9) && *aut->html - aut->s->body >= 2 &&
         (unsigned char) (*aut->html)[-1] == 0x80 &&
         (unsigned char) (*aut->html)[-2] == 0xE2);
    hts_boolean comment_ends = HTS_FALSE;
    hts_boolean code;

    /* An attribute decodes &quot; and &#39; before the script reads them, as
       the link scanner does, so the entity's last byte is read as its quote. */
    if (aut->s->entity_last != NULL && *aut->html > aut->s->entity_start &&
        *aut->html <= aut->s->entity_last) {
      if (*aut->html < aut->s->entity_last)
        return;
      c = (unsigned char) aut->s->entity_quote;
      aut->s->entity_start = aut->s->entity_last = NULL;
    } else if (c == '&' && b->entities) {
      int len;
      const char q = html_entity_quote(*aut->html, &len);

      aut->s->entity_start = aut->s->entity_last = NULL;
      if (q != '\0') {
        aut->s->entity_start = *aut->html;
        aut->s->entity_last = *aut->html + len - 1;
        aut->s->entity_quote = q;
        return;
      }
    }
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
    /* a JavaScript byte outside a <!-- --> line */
    code = js && !b->html_comment;
    /* In a stylesheet only '/' '*' opens a comment, so read the next byte
       afresh (#139, #2712). Not in <style>, which can run over javascript. */
    if (from == INSCRIPT_SLASH && c != '*' && aut->s->css_file) {
      from = INSCRIPT_START;
    }
    next = inscript_next(from, c);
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
    if (next == INSCRIPT_SLASH && code &&
        js_slash_opens_regex(*aut->html, aut->s->body, b, b->closed)) {
      next = INSCRIPT_SLASH_REGEX;
    } else if (next == INSCRIPT_TEMPLATE && !code) {
      next = INSCRIPT_START;
    }
    /* track each ${ until the '}' that pairs with it */
    if (from == INSCRIPT_TEMPLATE_DOLLAR && c == '{') {
      /* when memory runs out, the ${ stays text */
      if (!TypedArrayPush(aut->s->substs, 0))
        next = INSCRIPT_TEMPLATE;
    } else if (TypedArraySize(aut->s->substs) != 0 && !b->html_comment &&
               (from == INSCRIPT_START || from == INSCRIPT_SLASH)) {
      size_t *const braces =
          &TypedArrayAt(aut->s->substs, TypedArraySize(aut->s->substs) - 1);

      if (c == '{') {
        (*braces)++;
      } else if (c == '}') {
        if (*braces != 0) {
          (*braces)--;
        } else {
          TypedArraySize(aut->s->substs)--;
          next = INSCRIPT_TEMPLATE;
        }
      }
    }
    if (from == INSCRIPT_SLASH && next == INSCRIPT_START && code &&
        !comment_ends)
      b->division = HTS_TRUE;
    if ((from == INSCRIPT_START || from == INSCRIPT_SLASH) &&
        next != INSCRIPT_TEMPLATE && code && strchr("(){}?.:", c) != NULL &&
        c != '\0') {
      js_track_bracket(b, *aut->html, aut->s->body);
    }
    /* remember the last code byte, so that a comment reads as a blank */
    if (code && next == INSCRIPT_START && !is_realspace(c) &&
        from != INSCRIPT_COMMENT2 && !js_in_space(*aut->html, aut->s->body)) {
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
    if (aut->s->css_file) {
      if ((c == '\n' || c == '\r' || c == '\f') &&
          (from == INSCRIPT_INQUOTE || from == INSCRIPT_INQUOTE2)) {
        next = INSCRIPT_START;
      } else if (c == '\r' && (*aut->html)[1] == '\n' &&
                 (from == INSCRIPT_ANTISLASH_IN_QUOTE ||
                  from == INSCRIPT_ANTISLASH_IN_QUOTE2)) {
        next = from;
      }
    }
    if (aut->needs != NULL && code && from == INSCRIPT_START &&
        (next == INSCRIPT_INQUOTE || next == INSCRIPT_INQUOTE2 ||
         next == INSCRIPT_TEMPLATE) &&
        js_quote_opens_fetch(*aut->html, aut->s->body))
      aut->needs->fetch_calls++;
    aut->s->inscript_state_pos = (INSCRIPT) next;
  }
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

/* Can c be part of a cache, database or window name? */
static hts_boolean js_name_char(char c) {
  return hts_isalnum((unsigned char) c) || c == '_' || c == '-' || c == ' ';
}

/* Does s open with a scheme we fetch, then "//" and a host? A bare "https:"
   is a protocol name in code, not a link. */
static hts_boolean dirty_scheme_names_host(const char *s) {
  const size_t n = hts_fetched_scheme_len(hts_span_of(s));
  const char *const rest = s + n;

  return n != 0 && rest[0] == '/' && rest[1] == '/' && rest[2] != '\0' &&
         strchr("/\\ \t\r\n\v\f", rest[2]) == NULL;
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
   longer one? A dot glues, because the ".xxx" rows above own property names.
   Above 127 a name may be Unicode, so only a space ends one. */
static hts_boolean js_glues_keyword(const char *at, const char *buffer) {
  const unsigned char c = (unsigned char) html_prevc(at, buffer);

  if (c < 0x80)
    return hts_isalnum(c) || c == '_' || c == '$' || c == '.';
  /* a lone 0xA0 is a space where the page is not UTF-8 */
  if (c == 0xA0 && (at - buffer < 2 || (unsigned char) at[-2] < 0x80))
    return HTS_FALSE;
  return !js_in_space(at - 1, buffer);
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

/* The ASCII byte the reference body[j - 1..i), maybe with no ';', decodes
   to, or '\0'. */
static char js_entity_char(const char *body, size_t j, size_t i) {
  return html_ref_char(hts_span_at(body + j - 1, i + 1 - j), HTS_TRUE, NULL);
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
  const char c = j != 0 ? js_entity_char(body, j, i) : '\0';

  /* &lt; &gt; and &amp; decode to an operator, which a regex may follow */
  return j != 0 && (c == '\0' || strchr("<>&", c) == NULL);
}

/* Does body[0..i) end with "word", not glued to a name before it? */
static hts_boolean js_ends_word(const char *body, size_t i,
                                const char *const word) {
  const size_t n = strlen(word);

  return i >= n && memcmp(body + i - n, word, n) == 0 &&
         !js_glues_keyword(body + i - n, body);
}

/* Does body[0..i) end with one of the NULL-terminated "words", unglued? */
static hts_boolean js_ends_any(const char *body, size_t i,
                               const char *const *words) {
  for (; *words != NULL; words++) {
    if (js_ends_word(body, i, *words))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Does body[0..*i) end with the unglued "word", maybe followed by blanks?
   On success, it moves *i to the word's first byte. */
static hts_boolean js_word_before(const char *body, size_t *i,
                                  const char *word) {
  size_t j = *i;

  while (j != 0 && is_realspace(body[j - 1]))
    j--;
  if (!js_ends_word(body, j, word))
    return HTS_FALSE;
  *i = j - strlen(word);
  return HTS_TRUE;
}

/* Does buffer[0..*i) end with '(', maybe followed by blanks? On success, it
   moves *i to the '('. */
static hts_boolean js_call_paren_before(const char *buffer, size_t *i) {
  size_t j = *i;

  while (j != 0 && is_realspace(buffer[j - 1]))
    j--;
  if (j == 0 || buffer[j - 1] != '(')
    return HTS_FALSE;
  *i = j - 1;
  return HTS_TRUE;
}

/* Does the quote at "quote" open the first argument of fetch()? */
static hts_boolean js_quote_opens_fetch(const char *quote, const char *body) {
  size_t i;

  if (quote == NULL || body == NULL || quote <= body)
    return HTS_FALSE;
  i = (size_t) (quote - body);
  return js_call_paren_before(body, &i) && js_word_before(body, &i, "fetch");
}

/* Does "p" open a second argument that is exactly import.meta.url? */
static hts_boolean js_is_meta_url_arg(const char *p) {
  static const char meta[] = "import.meta.url";

  while (is_realspace(*p))
    p++;
  if (*p != ',')
    return HTS_FALSE;
  for (p++; is_realspace(*p); p++)
    ;
  if (strncmp(p, meta, sizeof(meta) - 1) != 0)
    return HTS_FALSE;
  for (p += sizeof(meta) - 1; is_realspace(*p); p++)
    ;
  return *p == ')';
}

/* Contract in htsparse.h; indexed so no pointer leaves the buffer. */
hts_boolean hts_js_quote_is_module_relative(const char *quote,
                                            const char *after,
                                            const char *buffer) {
  size_t i;

  if (quote == NULL || buffer == NULL || quote <= buffer)
    return HTS_FALSE;
  i = (size_t) (quote - buffer);
  if (!js_call_paren_before(buffer, &i))
    return HTS_FALSE;
  if (js_word_before(buffer, &i, "import"))
    return HTS_TRUE;
  return js_word_before(buffer, &i, "URL") &&
         js_word_before(buffer, &i, "new") && js_is_meta_url_arg(after);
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
                                        const js_bracket closed) {
  const char *const last = b->last;
  /* an expression may follow these keywords */
  static const char *const keywords[] = {HTS_SPAN_WORDS(
      "await", "case", "delete", "do", "else", "in", "instanceof", "new", "of",
      "return", "throw", "typeof", "void", "yield")};
  size_t i;
  char c;

  if (last == NULL || last < body || last >= slash || b->division)
    return HTS_TRUE;
  i = (size_t) (last + 1 - body);
  c = body[i - 1];
  if (c == ')')
    return closed == JS_BR_STMT;
  if (c == '}')
    return closed == JS_BR_BLOCK;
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
    if (c == ';' && body + i == slash && b->scanned_operator) {
      const size_t j = js_entity_start(body, i - 1, HTML_REF_MAX);

      return j == 0 || js_entity_char(body, j, i) != '<';
    }
    return b->scanned_operator;
  }
  /* A handler or javascript: URL decodes &lt, &#60 and the other operator
     entities with no ';' unless a name byte or '=' follows, and "last" is
     followed by neither. */
  if (b->entities && hts_isalnum((unsigned char) c)) {
    const size_t j = js_entity_start(body, i, 4);
    const char op = j != 0 ? js_entity_char(body, j, i) : '\0';

    /* &lt, &#60 or &#x3c right before the '/' is the < of an end tag */
    if (op != '\0' && strchr("<>&", op) != NULL)
      return body + i != slash || op != '<';
  }
  /* a '<' right before the '/' opens an end tag such as </a> */
  if (c == '<')
    return body + i != slash;
  if (c != '\0' && strchr("(,=:[!&|?;*%^~", c) != NULL)
    return HTS_TRUE;
  /* keywords end in these */
  if (c < 'a' || c > 'z' || strchr("defnotw", c) == NULL)
    return HTS_FALSE;
  return js_ends_any(body, i, keywords);
}

/* What does a { open after a ':' whose innermost bracket is "top"? */
static js_bracket js_colon_opens(const js_bracket top) {
  switch (top) {
  case JS_BR_TERNARY:
  case JS_BR_OBJECT:
  case JS_BR_PAREN:
  case JS_BR_STMT:
    return JS_BR_OBJECT;
  case JS_BR_NONE:
  case JS_BR_BLOCK:
    return JS_BR_BLOCK;
  }
  return JS_BR_BLOCK;
}

static void js_track_bracket(script_brackets *const b, const char *const at,
                             const char *const body) {
  static const char *const statement_parens[] = {
      HTS_SPAN_WORDS("if", "while", "for", "with")};
  /* keywords that js_slash_opens_regex() counts as operators */
  static const char *const block_keywords[] = {HTS_SPAN_WORDS("else", "do")};
  const char c = *at;
  const size_t n = TypedArraySize(b->open);
  const js_bracket top = n != 0 ? TypedArrayAt(b->open, n - 1) : JS_BR_NONE;
  size_t i = (size_t) (at - body);
  js_bracket kind;

  if (c == ')' || c == '}') {
    /* a mismatched ) or } is harmless: each reads only its own kind */
    b->closed = top;
    if (n != 0)
      TypedArraySize(b->open)--;
    return;
  }
  /* the second byte of ?. or ?? undoes the ? its first one pushed, but ?.5
     is a ternary */
  if (((c == '.' && !hts_isdigit((unsigned char) at[1])) || c == '?') &&
      i != 0 && body[i - 1] == '?') {
    if (top == JS_BR_TERNARY)
      TypedArraySize(b->open)--;
    return;
  }
  if (c == ':') {
    if (top == JS_BR_TERNARY)
      TypedArraySize(b->open)--;
    b->colon = js_colon_opens(top);
    return;
  }
  if (c != '(' && c != '{' && c != '?')
    return;
  i = b->last != NULL && b->last >= body && b->last < at
          ? (size_t) (b->last + 1 - body)
          : 0;
  if (c == '?') {
    kind = JS_BR_TERNARY;
  } else if (c == '(') {
    kind = JS_BR_PAREN;
    if (js_ends_any(body, i, statement_parens))
      kind = JS_BR_STMT;
    /* for await (...) */
    if (i != 0 && body[i - 1] == 't' && js_ends_word(body, i, "await") &&
        b->before_word != NULL && b->before_word >= body &&
        b->before_word < b->last &&
        js_ends_word(body, (size_t) (b->before_word + 1 - body), "for"))
      kind = JS_BR_STMT;
  } else if (i != 0 && body[i - 1] == ':') {
    kind = b->colon;
  } else if (i >= 2 && body[i - 1] == '{' && body[i - 2] == '$') {
    kind = JS_BR_OBJECT; /* the code of a ${...} is an expression */
  } else if (i == 0 ||
             (body[i - 1] != '\0' && strchr(";{", body[i - 1]) != NULL) ||
             (i >= 2 && body[i - 1] == '>' && body[i - 2] == '=')) {
    kind = JS_BR_BLOCK;
  } else {
    /* where an expression may start, a { opens an object literal */
    kind = js_slash_opens_regex(at, body, b, JS_BR_NONE) ? JS_BR_OBJECT
                                                         : JS_BR_BLOCK;
    if (kind == JS_BR_OBJECT && js_ends_any(body, i, block_keywords))
      kind = JS_BR_BLOCK;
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

/* Is the <script> tag an ES module, which a browser refuses from disk? */
static hts_boolean script_tag_is_module(const hts_tag *tag) {
  hts_tag_attr at;
  hts_span rest;

  if (!hts_tag_find(tag, "type", &at))
    return HTS_FALSE;
  rest = at.value;
  return hts_span_eq_ci(hts_span_trim(hts_span_take_until(&rest, ";>"),
                                      HTS_REALSPACES, HTS_REALSPACES),
                        hts_span_of("module"));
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
  return hts_fetched_scheme_len(hts_span_at(s, strnlen(s, 6))) != 0;
}

/* Contract in htsparse.h. */
hts_boolean hts_js_scan_link(httrackp *opt, const char *cursor,
                             const char *buffer, hts_boolean in_tag,
                             char tag_lastc, hts_boolean in_css,
                             hts_js_link *link) {
  enum {
    JS_KW_ATTR_START = 1,  // only at the start of an onXXX= value
    JS_KW_AFTER_SPACE = 2, // only after a blank
    JS_KW_UNGLUED = 4,     // not the tail of a longer name
    JS_KW_CSS_BARE = 8,    // CSS may leave the argument unquoted
    JS_KW_OPEN = 16,       // the first argument may be a mime type or a method
    JS_KW_IMPORT = 32,     // a media condition may follow the URL
    JS_KW_SPECIFIER = 64   // an ES module specifier, which must be a path
  };

  // first match wins; "end" is NULL where the URL ends a statement
  static const struct {
    const char *kw;
    char expected; // byte that must follow the keyword, or none
    const char *end;
    unsigned flags;
  } keywords[] = {
      {".src", '=', NULL, 0},                     // nom.src="image";
      {"src", '=', NULL, JS_KW_ATTR_START},       // onXXX='src="image";'
      {".location", '=', NULL, 0},                // document.location="doc"
      {":location", '=', NULL, 0},                // javascript:location="doc"
      {"location", '=', NULL, JS_KW_AFTER_SPACE}, // location="doc"
      {".href", '=', NULL, 0},                    // a.href="doc"
      {".open", '(', "),", JS_KW_OPEN},           // window.open("doc",..
      {".replace", '(', ")", 0},                  // window.replace("url")
      {".link", '(', ")", 0},                     // window.link("url")
      {".url", '(', ")", 0},                      // obj.url("doc")
      {"url", '(', ")", JS_KW_UNGLUED | JS_KW_CSS_BARE}, // url(url)
      {"import", '\0', NULL, JS_KW_IMPORT},              // import "url"
      {"from", '\0', NULL, JS_KW_SPECIFIER}}; // import x from "./mod.js"

  const size_t nkeywords = sizeof(keywords) / sizeof(keywords[0]);
  const char *a = cursor;
  const char *expected_end;
  char expected;
  unsigned flags = 0;
  hts_boolean can_avoid_quotes;
  int entity_len = 0;
  size_t k;

  link->offset = 0;
  link->length = 0;
  link->unquoted_end = '\0';
  link->is_module = HTS_FALSE;
  link->escape_parens = HTS_FALSE;
  link->entity_quote = '\0';

  /* Can we parse javascript ? */
  if ((opt->parsejava & HTSPARSE_NO_JAVASCRIPT) != 0)
    return HTS_FALSE;

  for (k = 0; k < nkeywords; k++) {
    char before;

    a = cursor;
    if (!hts_skip_prefix_ci(&a, keywords[k].kw))
      continue;
    flags = keywords[k].flags;
    before = html_prevc(cursor, buffer);
    if ((flags & JS_KW_ATTR_START) && !(in_tag && before == tag_lastc))
      continue;
    // or at the start of a handler, as in onclick="location='doc'"
    if ((flags & JS_KW_AFTER_SPACE) && !hts_isspace((unsigned char) before) &&
        !(in_tag && before == tag_lastc))
      continue;
    /* A name merely ending in the keyword is no match, or the default rule
       takes its assignment as a link. */
    if ((flags & JS_KW_UNGLUED) && (in_css ? css_glues_keyword(cursor, buffer)
                                           : js_glues_keyword(cursor, buffer)))
      continue;
    // a quote before "from" ends a string, and no import clause starts there
    if ((flags & JS_KW_SPECIFIER) &&
        (js_glues_keyword(cursor, buffer) || before == '"' || before == '\'' ||
         before == '`'))
      continue;
    break;
  }
  if (k == nkeywords)
    return HTS_FALSE;
  expected = keywords[k].expected;
  if (keywords[k].end != NULL)
    expected_end = keywords[k].end;
  else if (in_tag)
    expected_end = ";\"\'"; // a href="javascript:doc.location='foo'" ends on
                            // the attribute's quote
  else
    expected_end = ";";
  /* CSS writes url(foo.png) unquoted, but JavaScript's new URL(x) matches the
     same token, so an unquoted operand there rewrites the expression itself. */
  can_avoid_quotes = (flags & JS_KW_CSS_BARE) != 0 && in_css;

  while (is_realspace(*a))
    a++;
  if ((*a != expected) && expected)
    return HTS_FALSE;
  if (expected)
    a++;
  while (is_realspace(*a))
    a++;
  // an attribute may quote with an entity: onclick="f(&quot;a.html&quot;)"
  const char entity_quote = in_tag && (can_avoid_quotes || !in_css)
                                ? html_entity_quote(a, &entity_len)
                                : '\0';
  if ((*a != 34) && (*a != '\'') && (!can_avoid_quotes) && entity_quote == '\0')
    return HTS_FALSE;

  {
    const char *b, *c;
    int ndelim = 1;    // length of the opening delimiter
    int close_len = 1; // length of the closing delimiter
    int valid_url = 0;

    if (entity_quote != '\0') {
      ndelim = entity_len;
      a += ndelim;
    } else if ((*a == 34) || (*a == '\''))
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
      while ((*b != ')') && (*b != '\0')) {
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
                  ((flags & JS_KW_IMPORT) && *(b + 1 + close_len) == ' ');
    }
    if (!valid_url)
      return HTS_FALSE;
    // URL end = last char (b), not the delimiter
    c = b;
    if ((int) (c - a + 1) == 0) // nothing between the delimiters
      return HTS_FALSE;
    if (flags & JS_KW_OPEN) {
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
    // xhr.open("GET"), caches.open("v1") and indexedDB.open("my-db") take a
    // method or a name made of word characters, not a URL (#218)
    if (a != NULL && (flags & JS_KW_OPEN)) {
      const hts_span arg = hts_span_at(a, (size_t) (c - a + 1));
      size_t i;

      for (i = 0; i < arg.len && js_name_char(arg.p[i]); i++)
        ;
      if (i == arg.len)
        a = NULL;
    }
    // "jquery" names a module the loader resolves, never a file
    if (a != NULL && (flags & JS_KW_SPECIFIER) && !js_specifier_is_url(a))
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
    link->unquoted_end = can_avoid_quotes && !ndelim ? ')' : '\0';
    link->escape_parens = can_avoid_quotes;
    link->entity_quote = entity_quote;
    /* CSS @import hits the same keyword, and module_base is inert in CSS. */
    link->is_module =
        (flags & (JS_KW_IMPORT | JS_KW_SPECIFIER)) != 0 && !in_css;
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

/* Copy 's' with blanks, " ' < > and high bytes encoded, \ too if script, and &
   as &amp; if html. A blank ends an unquoted attribute, and a raw high byte can
   eat the next byte in a multibyte page.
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
    if (c <= ' ' || c >= 0x80 || c == '"' || c == '\'' || c == '<' ||
        c == '>' || (script && c == '\\')) {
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
  const hts_boolean *link_decodes;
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

/* Remove the len bytes at offset at, which must be in the sink. */
static void sink_cut(parse_sink *const sink, const size_t at,
                     const size_t len) {
  char *const buf = TypedArrayElts(sink->buf);
  const size_t size = TypedArraySize(sink->buf);

  assertf(at <= size && len <= size - at);
  if (len != 0) {
    memmove(buf + at, buf + at + len, size - at - len);
    sink_set_size(sink, size - len);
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
  return *sink->inscript && !*sink->inscript_tag && !*sink->inscriptgen &&
         !*sink->link_decodes;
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

/* Append the URL piece 's' with blanks, " ' < > and high bytes
   percent-encoded, and \ too in a script string, then html-escaped like
   sink_add_htmlescaped(). */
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

/* Append the path 'fil' with no host, as -K3 writes it. A path a browser
   would read as "//host" (after dropping TAB, CR, LF, or with a backslash for
   a slash) gets the URL standard's "/." in front. 'open_ended' is set when
   page text follows the path directly. */
static void sink_add_root_path(parse_sink *const sink, const char *const fil,
                               const hts_boolean open_ended) {
  if (fil[0] == '/') {
    const char *a = fil + 1;

    while (is_retorsep(*a))
      a++;
    if (*a == '/' || *a == '\\' || (open_ended && *a == '\0'))
      sink_add(sink, "/.");
  }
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
  parse_script script = {.inscript = 1,
                         .incss = mode.incss ? 1 : 0,
                         .css_file = mode.css_file,
                         .js_literals = mode.js_literals,
                         .inscript_state_pos = INSCRIPT_START,
                         .substs = EMPTY_TYPED_ARRAY,
                         .brackets = {.open = EMPTY_TYPED_ARRAY},
                         .body = s};
  const char *html = s;
  const script_automate aut = {&script, &html, NULL};
  size_t i = 0;

  script_brackets_reset(&script.brackets, mode.entities);
  assertf(out.size != 0);
  for (; *html != '\0' && i + 1 < out.size; html++, i++) {
    hts_automate_lookup(&aut);
    out.p[i] = script_state_class(script.inscript_state_pos);
  }
  out.p[i] = '\0';
  TypedArrayFree(script.substs);
  TypedArrayFree(script.brackets.open);
  return out.p;
}

char *hts_parse_sink_selftest(const hts_boolean enabled, const int inscript,
                              const int inscript_tag, const int inscriptgen,
                              const char *const s) {
  const hts_boolean link_decodes = HTS_FALSE;
  parse_sink sink = {.buf = EMPTY_TYPED_ARRAY,
                     .oom = HTS_FALSE,
                     .limit = hts_parse_sink_limit(0),
                     .enabled = enabled,
                     .inscript = &inscript,
                     .inscript_tag = &inscript_tag,
                     .inscriptgen = &inscriptgen,
                     .link_decodes = &link_decodes};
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
  const hts_boolean link_decodes = HTS_FALSE;
  parse_sink sink = {.buf = EMPTY_TYPED_ARRAY,
                     .limit = limit,
                     .enabled = HTS_TRUE,
                     .inscript = &inscript,
                     .inscript_tag = &inscript,
                     .inscriptgen = &inscript,
                     .link_decodes = &link_decodes};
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
    // the port runs to the end of the authority, so "h:80.evil.test" keeps
    // its ":80" rather than become the host "h.evil.test"
    char *const b = a + (hts_authority_end(a) - a);
    char saved;
    int port;
    hts_boolean is_default;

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

/* Drop the link, logging WHY. Returns HTS_FALSE, for a caller to return. */
static hts_boolean link_reject(httrackp *opt, htsmoduleStructExtended *stre,
                               const char *why, const char *link) {
  *stre->error_ = 1;
  hts_log_print(opt, LOG_DEBUG, "link rejected (%s) %s", why,
                url_nologin(opt, link));
  return HTS_FALSE;
}

/* Percent-encode the control bytes of a link in place, as a browser does
   (#982). A byte grows to three, so a link that outgrows the buffer is dropped
   (*stre->error_ set, HTS_FALSE returned) rather than clipped. */
static hts_boolean escape_link_controls(httrackp *opt,
                                        htsmoduleStructExtended *stre,
                                        hts_buf link) {
  char BIGSTK tempo[HTS_URLMAXSIZE * 2];

  if (escape_control_url(link.p, HTS_BUF(tempo)) >=
      sizeof(tempo) - HTS_LINK_TAIL_ROOM)
    return link_reject(opt, stre, "control bytes do not fit", link.p);
  hts_buf_cpy(link, tempo);
  return HTS_TRUE;
}

/* Does LINK open with letters and a ':', which ident_url_resolve() reads as a
   scheme? */
static hts_boolean link_has_scheme(const char *link) {
  while (hts_isalpha((unsigned char) *link))
    link++;
  return *link == ':';
}

/* Decode the escapes and entities of a link, convert its path to UTF-8 and
   re-escape its query. RAW_TEXT keeps its entities, as in script or style
   text. Returns HTS_FALSE, with *stre->error_ set, when the link no longer
   fits. */
static hts_boolean decode_link_escapes(htsmoduleStruct *str,
                                       htsmoduleStructExtended *stre,
                                       hts_buf link, hts_buf catbuff,
                                       const hts_boolean raw_text) {
  httrackp *const opt = (httrackp *) str->opt;
  char *const lien = link.p;

  // NULL when UTF-8 conversion is off (-%T0)
  hts_boolean declared;
  const char *const charset = page_charset(str, &declared);
  const int hasCharset = charset != NULL;
  char BIGSTK query[HTS_URLMAXSIZE * 2];
  hts_boolean had_scheme;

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
      if (strlen(s) >= link.size - HTS_LINK_TAIL_ROOM) {
        *stre->error_ = 1;
        hts_log_print(opt, LOG_WARNING,
                      "Link is too long after charset conversion: %s",
                      url_nologin(opt, lien));
        freet(s);
        return HTS_FALSE;
      }
      hts_buf_cpy(link, s);
      freet(s);
    }
  }

  // decode URI entities with UTF-8 charset
  if (!raw_text && hts_unescapeEntities(lien, link) != 0) {
    hts_log_print(opt, LOG_WARNING, "could not decode URI '%s' as UTF-8",
                  url_nologin(opt, lien));
  }

  // a browser reads the scheme here, before any %XX is decoded
  had_scheme = link_has_scheme(lien);

  // Unescape %XX, but not yet high-chars, after the entities as a browser
  // does: "&%73ol;" is no entity, and must not become "&sol;" then '/'
  hts_buf_cpy(link,
              unescape_http_unharm(catbuff.p, catbuff.size, lien,
                                   1 | 2)); /* note: '%' is still escaped */

  // "%68ttp://host/x" is a path of this site: "./" keeps it one (RFC 3986 4.2)
  if (!had_scheme && link_has_scheme(lien)) {
    const size_t len = strlen(lien);

    if (len >= link.size - HTS_LINK_TAIL_ROOM - 2)
      return link_reject(opt, stre, "path does not fit", lien);
    memmove(lien + 2, lien, len + 1);
    memcpy(lien, "./", 2);
  }

  // decode query entities with the page charset, out-of-place
  // because the escape grows it (#854)
  if (hasCharset && !raw_text) {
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
    return HTS_FALSE;

  // we need to encode query string non-ascii chars,
  // leaving the encoding as-is (unlike the file part)
  // and copy back query
  {
    const size_t cap = link.size - HTS_LINK_TAIL_ROOM;
    const size_t used = strlen(lien);

    // the append grows the query too, and clips silently on
    // overflow: drop, or we fetch a query nobody wrote (#982)
    if (used >= cap ||
        append_escape_check_url(query, hts_buf_at(lien, cap)) >= cap - used)
      return link_reject(opt, stre, "query does not fit", lien);
  }
  return HTS_TRUE;
}

/* What htsparse() knows about the link at the cursor, reset for each byte. */
typedef struct parse_link {
  int p;       /* offset from html to a link value, 0 none, -1 stop looking */
  int valid_p; /* take the link even when p is 0 */
  int module_base;           /* module-relative: resolve against the script */
  int module_specifier;      /* module-relative, in code: write a "./" */
  hts_boolean script_guess;  /* a -%P string or module specifier in code */
  int ending_p;              /* the quote that ends the value, or 0 */
  const char *value_end;     /* where a tag attribute's value ends, or NULL */
  const char *scan_end; /* a script or -%P link must end before this, or NULL */
  hts_boolean escape_parens; /* is this a CSS url()? */
  char entity_end;           /* quote of an entity-quoted url() */
  int archivetag_p;          /* archive=: comma-separated archives */
  int srcset_p;              /* srcset="url1 480w, url2 2x": list of URLs */
  int dataattr_p;            /* data-src / data-srcset: may hold a template */
  int unquoted_script;       /* an unquoted script link: quotes do not end it */
  hts_link_role p_type;      /* what the link is for */
  hts_boolean p_xmlbase;     /* the base came from xml:base= */
  hts_boolean base_unused;   /* a <base> a browser does not use: emptied */
  hts_boolean base_in_srcdoc; /* a <base> resolved against the base around */
  int p_nocatch;             /* write the link but do not fetch it */
  int p_searchMETAURL;       /* look for ..URL=<url> */
  char meta_quote;           /* the quote after URL=, which ends the URL */
  int add_class;             /* add .class if missing */
} parse_link;

static int base_is_slash(char c) { return c == '/' || c == '\\'; }

/* Read a base as browsers do. A base with the page's scheme
   and no "//" becomes the relative rest, and *DROPPED is set. Returns
   HTS_FALSE for a base browsers ignore, such as an empty host. */
static hts_boolean base_check_host(hts_buf link, const char *page_adr,
                                   hts_boolean *dropped) {
  char *const lien = link.p;
  const size_t scheme_len = hts_fetched_scheme_len(hts_span_of(lien));
  char BIGSTK tmp[HTS_URLMAXSIZE * 2];
  char scheme[8];
  const char *rest = lien + scheme_len;
  const char *end, *host;

  *dropped = HTS_FALSE;
  if (scheme_len == 0) {
    const char *a = lien;

    if (base_is_slash(lien[0]) && base_is_slash(lien[1])) {
      // protocol-relative: the authority follows
    } else {
      if (hts_isalpha((unsigned char) *a)) {
        while (hts_isalnum((unsigned char) *a) || *a == '+' || *a == '-' ||
               *a == '.')
          a++;
        // a scheme httrack does not fetch, but not the legacy host:port
        if (*a == ':' && strncmp(a + 1, "//", 2) != 0 &&
            !hts_isdigit((unsigned char) a[1])) {
          const char *const auth_end = lien + strcspn(lien, "/\\?#");
          const char *const at = memchr(lien, '@', auth_end - lien);

          // nor the legacy user:pass@host/ form, which a path follows
          return at != NULL && at + 1 < auth_end && *auth_end == '/';
        }
      }
      return HTS_TRUE;
    }
  } else {
    hts_boolean same;

    if (scheme_len > sizeof(scheme))
      return HTS_FALSE; // cannot happen: the longest is "https:"
    memcpy(scheme, lien, scheme_len - 1);
    scheme[scheme_len - 1] = '\0';
    same = link_has_authority(page_adr) ? adr_scheme_is(page_adr, scheme)
                                        : hts_streq_ci(scheme, "http");
    if (same && strncmp(rest, "//", 2) != 0) {
      if (*rest == '\0')
        return HTS_FALSE; // the page itself, as no base
      memmove(lien, rest, strlen(rest) + 1);
      *dropped = HTS_TRUE;
      return HTS_TRUE;
    }
  }

  // every slash before the authority is skipped
  while (base_is_slash(*rest))
    rest++;
  end = rest + strcspn(rest, "/\\?#");
  for (host = end; host > rest && host[-1] != '@'; host--)
    ;
  if (host == end || *host == ':')
    return HTS_FALSE; // empty host
  if (!hts_buf_try_cpy(HTS_BUF(tmp), scheme_len != 0 ? scheme : "") ||
      !hts_buf_try_cat(HTS_BUF(tmp), scheme_len != 0 ? "://" : "//") ||
      !hts_buf_try_cat(HTS_BUF(tmp), rest) || !hts_buf_try_cpy(link, tmp))
    return HTS_FALSE;
  return HTS_TRUE;
}

/* May the "./" in front of link be dropped? Only before a plain name, because
   the rest alone could name another host, folder or query (RFC 3986 4.2). */
static hts_boolean link_dot_slash_is_redundant(const char *link,
                                               const hts_link_role p_type) {
  size_t name;

  if (link[0] != '.' || link[1] != '/')
    return HTS_FALSE;
  if (p_type == HTS_LINK_BASE && link_base_is_hostname(link + 2))
    return HTS_FALSE;
  name = strcspn(link + 2, ":/?");
  return name != 0 && link[2 + name] != ':';
}

/* Give link, just joined to a base, the page's login when it stays on the
   page's address and in the page's login folder, as a link without a base. */
static void base_link_login(httrackp *opt, int ptr, hts_buf link) {
  const char *const page = heap_adr(opt, ptr);
  const char *const host = jump_identification_const(page);
  const char *const login = adr_jump_protocol(page);
  const char *const authority = strstr(link.p, "//");
  lien_adrfil af;
  char BIGSTK bare[HTS_URLMAXSIZE * 2];
  char BIGSTK scoped[HTS_URLMAXSIZE * 2];
  char BIGSTK joined[HTS_URLMAXSIZE * 2];

  if (!link_has_authorization(page) || authority == NULL ||
      ident_url_absolute(link.p, &af) < 0 ||
      !adr_drop_login(HTS_BUF(bare), page) || !hts_streq_ci(bare, af.adr) ||
      !adr_login_for_path(HTS_BUF(scoped), page, heap_fil(opt, ptr), af.fil) ||
      !link_has_authorization(scoped))
    return;
  if (hts_buf_printf(HTS_BUF(joined), "%.*s%.*s%s",
                     (int) (authority + 2 - link.p), link.p,
                     (int) (host - login), login, authority + 2) &&
      strlen(joined) < link.size)
    hts_buf_cpy(link, joined);
}

/* Store a base or codebase link, or prefix another link with the base that
   applies. Returns HTS_FALSE, with *stre->error_ set, when it drops the link,
   which a link other than a base only does for its length. */
static hts_boolean resolve_link_base(htsmoduleStruct *str,
                                     htsmoduleStructExtended *stre,
                                     hts_buf link, const parse_link *lk) {
  httrackp *const opt = (httrackp *) str->opt;
  const hts_link_role p_type = lk->p_type;
  const int ptr = *str->ptr_;
  htsblk *const r = stre->r_;
  char *const codebase = stre->codebase;
  char *const base = stre->base;
  char *const lien = link.p;
  hts_boolean scheme_dropped = HTS_FALSE;

  hts_log_print(opt, LOG_DEBUG, "position link check %s",
                url_nologin(opt, lien));

  if (link_role_is_base(p_type)) {
    if (p_type == HTS_LINK_BASE &&
        !base_check_host(link, heap_adr(opt, ptr), &scheme_dropped)) {
      *stre->error_ = 1;
      hts_log_print(opt, LOG_DEBUG, "base ignored as browsers do: %s",
                    url_nologin(opt, lien));
      return HTS_FALSE;
    }

    // only the path names the directory: a '/' in the query closes none
    lien[strcspn(lien, "?#")] = '\0';
    if (!strnotempty(lien))
      hts_buf_cpy(link, "./"); // the page's own directory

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
    if (p_type == HTS_LINK_BASE && !scheme_dropped &&
        !link_has_authority(lien) && link_base_is_hostname(lien)) {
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
    /* resolve a relative base against the page, or a srcdoc's against the
       base of the document around it, which "base" holds until then */
    if (!link_has_authority(lien)) {
      lien_adrfil af2, around;
      const hts_boolean use_around =
          lk->base_in_srcdoc && ident_url_absolute(base, &around) >= 0;

      if (ident_url_relatif(lien, use_around ? around.adr : heap_adr(opt, ptr),
                            use_around ? around.fil : heap_fil(opt, ptr),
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
        char BIGSTK bare[HTS_URLMAXSIZE * 2];

        // later links join the base as text, and would all inherit its login
        // fits: the guard above, and dropping the login only shortens af2.adr
        (void) !adr_drop_login(HTS_BUF(bare), af2.adr);
        // an https page's address already names its scheme
        (void) !hts_url_absolute(link, bare, af2.fil);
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
        if (!lk->base_unused &&
            (!lk->p_xmlbase || !is_html_mime_type(r->contenttype)))
          strlcpybuff(base, lien, HTS_URLMAXSIZE * 2);
      } else {
        strlcpybuff(codebase, lien, HTS_URLMAXSIZE * 2);
      }

      hts_log_print(opt, LOG_DEBUG, "code/codebase link %s base %s",
                    url_nologin(opt, lien), url_nologin(opt, base));
    }
    return !*stre->error_;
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
              base_link_login(opt, ptr, link);

              hts_log_print(opt, LOG_DEBUG,
                            "link modified with code/codebase %s",
                            url_nologin(opt, lien));
            }
          } else {
            *stre->error_ = 1;
            hts_log_print(opt, LOG_ERROR, "Link %s too long with base href",
                          url_nologin(opt, lien));
            return HTS_FALSE;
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
              base_link_login(opt, ptr, link);

              hts_log_print(opt, LOG_DEBUG,
                            "link modified with code/codebase %s",
                            url_nologin(opt, lien));
            } else {
              *stre->error_ = 1;
              hts_log_print(opt, LOG_ERROR, "Link %s too long with base href",
                            url_nologin(opt, lien));
              return HTS_FALSE;
            }
          }
        }
      }
    }
  }
  return HTS_TRUE;
}

/* Does the HTTP charset, or else the page's meta, declare ISO-2022-JP? A UTF-8
   byte order mark overrides both. */
static hts_boolean page_is_iso2022jp(const htsblk *const r) {
  static const char *const labels[] = {"iso-2022-jp", "csiso2022jp", NULL};

  if (r->size >= 3 && memcmp(r->adr, "\xEF\xBB\xBF", 3) == 0)
    return HTS_FALSE;

  char *meta = r->charset[0] == '\0' && is_html_mime_type(r->contenttype)
                   ? hts_getCharsetFromMeta(hts_blk_body(r))
                   : NULL;
  const char *const charset = meta != NULL ? meta : r->charset;
  const hts_span label =
      hts_span_trim(hts_span_of(charset), HTS_HTML_SPACES, HTS_HTML_SPACES);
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

/* parse_state keeps here the tag the loop scans. */
typedef struct parse_tag {
  hts_boolean open;        /* the loop steps through cur's attributes */
  const char *intag_start; /* the '<' of the current tag */
  const char *intag_name;  /* the current tag's name */
  int intag_start_valid;   /* intag_start points at a real tag */
  hts_tag_page page;       /* the reader's walk of the page */
  hts_tag cur;             /* the start or end tag last read */
  hts_span rest;           /* the attributes of cur not read yet */
  hts_tag_attr attr;       /* the attribute last read */
  const char *dirty_end;   /* -%P reads the value's bytes up to here */
  const char *refresh_at;  /* name of the content= of a refresh meta */
  uint64_t seen;           /* the roles read in this tag, by attr_role_bit */
  hts_boolean as_text;     /* a browser reads this tag as text */
  hts_span sri;            /* integrity= of a <script> or <link>, or empty */
  hts_boolean sri_drop;    /* sri is left out of the output */
  size_t sri_at;           /* sink offset where the copy of sri starts */
  size_t sri_end;          /* and ends; equal when none was copied */
} parse_tag;

/* parse_state keeps here what it knows of one document, the page or a srcdoc
   in it. A srcdoc starts with all of it zero but link_frame. */
typedef struct parse_doc {
  int link_frame; /* what a link with no target navigates, once known */
  hts_fetch_tag fetch_tag;        /* the tag a fetched link came from */
  const char *rcdata_close;       /* end of the <title> or <textarea> */
  hts_boolean rcdata_unclosed[2]; /* a <title>, <textarea> found no end */
  int parseall_lastc;             /* last byte seen by the parseall scan */
  hts_boolean sf_may_mark;        /* --single-file: mark this one? */
  hts_boolean base_seen;          /* a <base href> was read, and it wins */
  unsigned int foreign_depth;     /* open svg and math */
  unsigned int template_depth;    /* open template, outside svg and math */
  hts_boolean xml;                /* an XML document: script text is markup */
  const char *text_end;           /* end of the last text element, or NULL */
} parse_doc;

typedef TypedArray(char) srcdoc_bytes;

/* A srcdoc read inside a srcdoc this deep is left as a value. */
#define SRCDOC_MAX_DEPTH 8

/* A reference of a srcdoc value decodes to the dec_len bytes at dec, from the
   enc_len bytes at enc. Both offsets start at the value's first byte. */
typedef struct srcdoc_ref {
  size_t dec;
  size_t dec_len;
  size_t enc;
  size_t enc_len;
} srcdoc_ref;

typedef TypedArray(srcdoc_ref) srcdoc_refs;

/* The loop reads an iframe srcdoc as a document, and puts outer back at the
   value's end. */
typedef struct srcdoc_frame {
  hts_span value;      /* the value as written in the document around */
  hts_tag_quote quote; /* how that value is quoted */
  srcdoc_bytes doc;    /* the value decoded, then a NUL */
  char *doc_served;    /* doc with its hidden text shown, or NULL */
  srcdoc_refs refs;    /* the references of value, in order */

  struct { /* the document around */
    char *adr;
    LLint size;
    char *served;
    parse_tag tag;
    parse_script script;
    parse_doc doc;
    char base[HTS_URLMAXSIZE * 2];
  } outer;
} srcdoc_frame;

typedef TypedArray(srcdoc_frame) srcdoc_frames;

/* htsparse()'s state that lives across iterations of its byte loop. */
typedef struct parse_state {
  const char *html;      /* parse cursor */
  const char *lastsaved; /* one past the last byte copied to the sink */
  char *served; /* the page as served while its text is hidden, else NULL */
  parse_tag tag;
  parse_script script;
  parse_doc doc;

  struct {                /* facts about the whole page */
    const char *in_media; /* media link list kind ("LNK", "AAM"), or NULL */
    int nofollow;         /* stop scanning links */
    int parent_relative;  /* links resolve against the parent (.js) */
    int detect_title;     /* this page entered the index */
    int emited_footer;    /* footer comment tags emitted */
    hts_boolean bare_html_end;      /* </html> seen before any footer */
    const char *headless_meta_at;   /* the meta goes before this tag */
    time_t user_interact_timestamp; /* last user-interaction poll */
    int back_add_stats;       /* opt->state.back_add_stats at the last check */
    unsigned int stats_calls; /* engine_stats_tick() counter */
    hts_boolean warned_too_long; /* "Link is too long" already warned */
    hts_boolean warned_relative; /* "Error building relative" already warned */
    const char *js_line_at;      /* start of line js_line */
    const char *js_scan_at;      /* lines are counted up to here */
    LLint js_line;               /* line of js_scan_at, from 1 */
    unsigned js_lines;           /* js_unresolved lines this page wrote */
  } page;

  parse_sink sink;      /* output HTML */
  srcdoc_frames frames; /* the srcdoc values being read, the inner one last */
  size_t plain_from;    /* sink bytes from here are written, not yet escaped */
} parse_state;

/* Is the loop reading a srcdoc? */
static hts_boolean in_srcdoc(const parse_state *const ps) {
  return TypedArraySize(ps->frames) != 0;
}

/* Where is the decoded byte d of f written in its value? A byte inside a
   reference but its first maps to the reference's end. */
static size_t srcdoc_enc_offset(const srcdoc_frame *const f, const size_t d) {
  const srcdoc_ref *ref;
  size_t lo = 0, hi = TypedArraySize(f->refs);

  while (lo < hi) { // the last reference decoded at or before d
    const size_t mid = lo + (hi - lo) / 2;

    if (TypedArrayElts(f->refs)[mid].dec <= d)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo == 0)
    return d;
  ref = &TypedArrayElts(f->refs)[lo - 1];
  if (d == ref->dec)
    return ref->enc;
  if (d - ref->dec < ref->dec_len)
    return ref->enc + ref->enc_len;
  return ref->enc + ref->enc_len + (d - ref->dec - ref->dec_len);
}

/* Where is the byte p of the document the loop reads written in the page? */
static const char *srcdoc_page_at(const parse_state *const ps, const char *p) {
  size_t k;

  for (k = TypedArraySize(ps->frames); k > 0; k--) {
    const srcdoc_frame *const f = &TypedArrayElts(ps->frames)[k - 1];
    const size_t d = (size_t) (p - TypedArrayElts(f->doc));

    assertf(p >= TypedArrayElts(f->doc) && d < TypedArraySize(f->doc));
    p = f->value.p + srcdoc_enc_offset(f, d);
  }
  return p;
}

/* Append s to out so that a value quoted as q reads it back as s. Returns
   HTS_FALSE when memory runs out. */
static hts_boolean srcdoc_escape(srcdoc_bytes *const out, const hts_span s,
                                 const hts_tag_quote q) {
  size_t i;

  if (!TypedArrayReserve(*out, s.len * 6)) // "&quot;" is the longest
    return HTS_FALSE;
  for (i = 0; i < s.len; i++) {
    const char c = s.p[i];
    char ref[8];

    if (c == '&') {
      TypedArrayAppend(*out, "&amp;", 5);
    } else if (c == '"' && q != HTS_TAG_SINGLE) {
      TypedArrayAppend(*out, "&quot;", 6);
    } else if ((c == '\'' && q != HTS_TAG_DOUBLE) ||
               (q == HTS_TAG_BARE && c != '\0' && strchr(" \t\n\f\r<=>`", c))) {
      snprintf(ref, sizeof(ref), "&#%d;", (int) (unsigned char) c);
      TypedArrayAppend(*out, ref, strlen(ref));
    } else {
      TypedArrayAppend(*out, &c, 1);
    }
  }
  return HTS_TRUE;
}

/* Escape the sink bytes written since the last page copy for each srcdoc
   open, the inner one first. */
static void srcdoc_escape_tail(parse_state *const ps) {
  const size_t size = TypedArraySize(ps->sink.buf);
  size_t k = TypedArraySize(ps->frames);
  srcdoc_bytes in = EMPTY_TYPED_ARRAY, out = EMPTY_TYPED_ARRAY;
  hts_boolean ok;

  if (k == 0 || ps->plain_from >= size) {
    ps->plain_from = size;
    return;
  }
  TypedArrayAppend(in, &TypedArrayElts(ps->sink.buf)[ps->plain_from],
                   size - ps->plain_from);
  ok = TypedArraySize(in) == size - ps->plain_from;
  for (; ok && k > 0; k--) {
    const srcdoc_bytes swap = in;

    TypedArraySize(out) = 0;
    ok =
        srcdoc_escape(&out, hts_span_at(TypedArrayElts(in), TypedArraySize(in)),
                      TypedArrayElts(ps->frames)[k - 1].quote);
    in = out;
    out = swap;
  }
  if (ok) {
    sink_set_size(&ps->sink, ps->plain_from);
    sink_add_n(&ps->sink, hts_span_at(TypedArrayElts(in), TypedArraySize(in)));
  } else {
    ps->sink.oom = HTS_TRUE;
  }
  TypedArrayFree(in);
  TypedArrayFree(out);
  ps->plain_from = TypedArraySize(ps->sink.buf);
}

/* Append the page bytes [FROM, TO) as served, never the hidden text. In a
   srcdoc, FROM and TO are in its decoded bytes, and the page's are copied. */
static size_t sink_add_page_bytes(parse_state *const ps, const htsblk *const r,
                                  const char *from, const char *to) {
  const char *served = ps->served;
  const char *adr = r->adr;

  if (in_srcdoc(ps)) {
    const srcdoc_frame *const top = &TypedArrayElts(ps->frames)[0];

    srcdoc_escape_tail(ps);
    from = srcdoc_page_at(ps, from);
    to = srcdoc_page_at(ps, to);
    served = top->outer.served;
    adr = top->outer.adr;
  }
  const size_t at = TypedArraySize(ps->sink.buf);

  sink_add_n(&ps->sink,
             hts_span_at(served != NULL ? served + (from - adr) : from,
                         (size_t) (to - from)));
  ps->plain_from = TypedArraySize(ps->sink.buf);
  return at;
}

/* As sink_add_page_bytes, but leave out a dropped integrity=, and note where
   a copied one lands, so that a later drop can take it out. */
static void sink_add_page(parse_state *const ps, const htsblk *const r,
                          const char *const from, const char *const to) {
  const char *const s = ps->tag.sri.p;
  const char *const e = ps->tag.sri.len != 0 ? hts_span_end(ps->tag.sri) : s;

  if (ps->tag.sri.len == 0 || from >= e || s >= to) {
    (void) sink_add_page_bytes(ps, r, from, to);
    return;
  }
  if (from < s)
    (void) sink_add_page_bytes(ps, r, from, s);
  if (!ps->tag.sri_drop) {
    // copied in pieces: whatever lands between them is inside sri too
    const size_t at =
        sink_add_page_bytes(ps, r, from > s ? from : s, to < e ? to : e);

    assertf(from <= s || ps->tag.sri_end != 0); // the first piece starts at s
    if (from <= s)
      ps->tag.sri_at = at;
    ps->tag.sri_end = TypedArraySize(ps->sink.buf);
  }
  if (e < to)
    (void) sink_add_page_bytes(ps, r, e, to);
}

/* Free what f holds. */
static void srcdoc_frame_free(srcdoc_frame *const f) {
  TypedArrayFree(f->doc);
  TypedArrayFree(f->refs);
  freet(f->doc_served);
}

/* Free what a parse holds and put back the hidden text. */
static void parse_state_release(parse_state *const ps, htsblk *const r) {
  size_t k;

  if (in_srcdoc(ps)) { // an early return inside a srcdoc
    const srcdoc_frame *const top = &TypedArrayElts(ps->frames)[0];

    r->adr = top->outer.adr;
    r->size = top->outer.size;
    ps->served = top->outer.served;
  }
  for (k = 0; k < TypedArraySize(ps->frames); k++)
    srcdoc_frame_free(&TypedArrayElts(ps->frames)[k]);
  TypedArrayFree(ps->frames);
  iso2022jp_show_text(r, &ps->served);
  TypedArrayFree(ps->sink.buf);
  TypedArrayFree(ps->script.substs);
  TypedArrayFree(ps->script.brackets.open);
}

/* Put the script automaton back in code, outside any ${...}, for a body that
   begins at "body" or later. */
static void script_state_reset(parse_state *const ps, const char *body) {
  ps->script.inscript_state_pos = INSCRIPT_START;
  ps->script.entity_start = ps->script.entity_last = NULL;
  TypedArraySize(ps->script.substs) = 0;
  script_brackets_reset(&ps->script.brackets, HTS_FALSE);
  ps->script.body = body;
  ps->script.js_literals = HTS_TRUE;
  ps->script.template_body = HTS_FALSE;
}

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
      sink_add(&ps->sink, HTS_CHARSET_META_OPEN);
      sink_add(&ps->sink, r->charset);
      sink_add(&ps->sink, HTS_CHARSET_META_CLOSE);
      sink_add(&ps->sink, eol);
    }
  }
}

/* Return the quote the attribute's value is written with, or '\0'. */
static char attr_quote(const hts_tag_attr *const at) {
  switch (at->quote) {
  case HTS_TAG_DOUBLE:
    return '"';
  case HTS_TAG_SINGLE:
    return '\'';
  case HTS_TAG_NO_VALUE:
  case HTS_TAG_BARE:
    break;
  }
  return '\0';
}

/* Move the cursor forward to p, copying the bytes it passes. */
static void parse_jump(parse_state *const ps, const htsblk *const r,
                       const char *const p) {
  assertf(p >= ps->html);
  ps->html = p;
  HT_add_adr;
}

/* Is the read tag of this kind and name? */
static hts_boolean tag_read_is(const parse_state *const ps,
                               const hts_tag_kind kind,
                               const char *const name) {
  return ps->tag.cur.kind == kind && hts_tag_is(&ps->tag.cur, name);
}

/* Is the read tag a start tag called name? */
static hts_boolean tag_name_is(const parse_state *const ps,
                               const char *const name) {
  return tag_read_is(ps, HTS_TAG_START, name);
}

/* Count the open elements a browser takes no <base> from. PR 7 may replace
   this with its own context. */
static void base_context_update(parse_state *const ps) {
  const hts_tag *const tag = &ps->tag.cur;
  const hts_boolean start = tag->kind == HTS_TAG_START;

  if (hts_tag_is(tag, "svg") || hts_tag_is(tag, "math")) {
    if (start && !tag->self_closing)
      ps->doc.foreign_depth++;
    else if (!start && ps->doc.foreign_depth > 0)
      ps->doc.foreign_depth--;
  } else if (hts_tag_is(tag, "template")) {
    // in svg, an svg element; so a counted template opens with no svg open
    if (start && ps->doc.foreign_depth == 0)
      ps->doc.template_depth++;
    else if (!start && ps->doc.template_depth > 0) {
      ps->doc.template_depth--;
      ps->doc.foreign_depth = 0; // it closes the svg and math opened inside
    }
  }
}

/* Does a browser take no <base> at this point of the page? */
static hts_boolean base_inert(const parse_state *const ps) {
  return ps->tag.as_text || ps->doc.foreign_depth > 0 ||
         ps->doc.template_depth > 0;
}

/* Is the attribute last read called name, compared without case? */
static hts_boolean attr_is(const parse_state *const ps,
                           const char *const name) {
  return hts_span_eq_ci(ps->tag.attr.name, hts_span_of(name));
}

/* Is the cursor at or past the end of the event handler it is in? */
static hts_boolean handler_ends_here(const parse_state *const ps) {
  return ps->html >= ps->script.handler_value_end;
}

/* Where does the element the start tag just read end, as a browser reads its
   content as text? NULL when no end tag follows. */
static const char *text_body_end(const parse_state *const ps,
                                 const htsblk *const r,
                                 const char *const name) {
  const char *const gt = ps->tag.cur.all.p + ps->tag.cur.all.len - 1;
  // by position, so a comment or CDATA inside cannot hide the end
  const hts_span body = hts_span_between(gt + 1, r->adr + r->size);
  const size_t close = hts_tag_body_end(body, name);

  return close < body.len ? body.p + close : NULL;
}

/* Is the tag at ps->html inside an element whose content a browser reads as
   text, so that it opens and closes nothing? Updates ps->doc.text_end.
   Unlike in_rcdata_element, which places the footer, an unclosed one runs to
   the page end and "<title/>" opens one, as in a browser. */
static hts_boolean in_text_element(parse_state *const ps,
                                   const htsblk *const r) {
  // the walk never enters the tags of a script or style body
  static const char *const tags[] = {"title",    "textarea", "xmp",
                                     "iframe",   "noembed",  "noframes",
                                     "noscript", "plaintext"};
  size_t i;

  if (ps->doc.text_end != NULL && ps->html < ps->doc.text_end)
    return HTS_TRUE;
  // in svg or math, a title or an iframe is a foreign element, not text
  if (ps->tag.cur.kind != HTS_TAG_START || ps->tag.cur.cut ||
      ps->doc.foreign_depth > 0)
    return HTS_FALSE;
  for (i = 0; i < sizeof(tags) / sizeof(tags[0]); i++) {
    if (hts_tag_is(&ps->tag.cur, tags[i])) {
      const char *const close = strcmp(tags[i], "plaintext") == 0
                                    ? NULL // it never ends
                                    : text_body_end(ps, r, tags[i]);

      ps->doc.text_end = close != NULL ? close : r->adr + r->size;
      break;
    }
  }
  return HTS_FALSE;
}

/* Is ps->html inside <title> or <textarea>? Updates ps->doc.rcdata_close. */
static hts_boolean in_rcdata_element(parse_state *const ps,
                                     const htsblk *const r) {
  static const char *const tags[] = {"title", "textarea"};
  size_t i;

  if (ps->doc.rcdata_close != NULL) {
    if (ps->html < ps->doc.rcdata_close)
      return HTS_TRUE;
    ps->doc.rcdata_close = NULL;
  }
  for (i = 0; i < sizeof(tags) / sizeof(tags[0]); i++) {
    if (tag_read_is(ps, HTS_TAG_START, tags[i]) &&
        !ps->doc.rcdata_unclosed[i]) {
      const char *const gt = ps->tag.cur.all.p + ps->tag.cur.all.len - 1;

      if (ps->tag.cur.cut || gt[-1] == '/') // <title /> holds no text
        return HTS_FALSE;
      ps->doc.rcdata_close = text_body_end(ps, r, tags[i]);
      // no later one can find an end either
      ps->doc.rcdata_unclosed[i] = ps->doc.rcdata_close == NULL;
      return ps->doc.rcdata_close != NULL;
    }
  }
  return HTS_FALSE;
}

/* Read the <meta> just opened: note its content= when it is a refresh. Does it
   ask robots not to follow this page's links? */
static hts_boolean meta_read(parse_state *const ps, const httrackp *const opt) {
  const hts_tag *const tag = &ps->tag.cur;
  hts_tag_attr content;
  hts_tag_attr http_equiv;
  hts_tag_attr name;
  char equiv[64];

  if (!hts_tag_find(tag, "content", &content))
    return HTS_FALSE;
  // a prefix, so "refresh;" and "refreshx" still refresh
  if (hts_tag_find(tag, "http-equiv", &http_equiv) &&
      hts_tag_value_decode(&http_equiv, HTS_BUF(equiv)) &&
      hts_starts_with_ci(equiv, "refresh")) {
    ps->tag.refresh_at = content.name.p;
  }
  if (opt->robots && hts_tag_find(tag, "name", &name) &&
      (hts_tag_value_is(&name, "robots") ||
       hts_tag_value_is(&name, "robots/"))) { // unquoted name=robots/>
    hts_span v = content.value;

    for (; v.len != 0; v = hts_span_skip(v, 1)) {
      if (hts_span_starts_with_ci(v, hts_span_of("nofollow")))
        return HTS_TRUE;
    }
  }
  return HTS_FALSE;
}

/* Does the tag read at the cursor run past the end of the <title> or
   <textarea> it is in? A browser reads all that content as text. */
static hts_boolean overruns_rcdata(const parse_state *const ps,
                                   const hts_tag *const tag) {
  const char *const close = ps->doc.rcdata_close;

  return close != NULL && tag->all.p < close &&
         tag->all.p + tag->all.len > close;
}

/* Return the integrity= of a <script> or <link>, or an empty span when it has
   none, or more than one, whose second one a drop would bring into force. */
static hts_span sri_span(const hts_tag *const tag) {
  const hts_span none = hts_span_at(tag->all.p, 0);
  hts_tag_attr at, other;
  hts_span rest = tag->attrs;
  int count = 0;
  const char *s, *e;

  if (tag->kind != HTS_TAG_START || tag->cut ||
      !(hts_tag_is(tag, "script") || hts_tag_is(tag, "link")) ||
      !hts_tag_find(tag, "integrity", &at))
    return none;
  while (hts_tag_attr_next(&rest, &other))
    count += hts_span_eq_ci(other.name, hts_span_of("integrity")) ? 1 : 0;
  if (count != 1)
    return none;
  s = at.name.p;
  e = at.quote == HTS_TAG_NO_VALUE ? hts_span_end(at.name)
                                   : hts_span_end(at.value);
  if (at.quote == HTS_TAG_DOUBLE || at.quote == HTS_TAG_SINGLE)
    e++;
  // the space before goes only if one still separates what follows
  if (hts_is_html_space(*e) || *e == '>')
    while (s > tag->attrs.p && hts_is_html_space(s[-1]))
      s--;
  return hts_span_at(s, (size_t) (e - s));
}

/* Does the page hold "<head", "<body" or "<meta" anywhere, even as text? */
static hts_boolean page_names_head_tag(hts_span s) {
  static const char *const names[] = {"head", "body", "meta"};
  size_t at;

  while ((at = hts_span_find(s, '<')) < s.len) {
    size_t i;

    s = hts_span_skip(s, at + 1);
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
      const size_t len = strlen(names[i]);

      if (hts_span_starts_with_ci(s, hts_span_of(names[i])) &&
          (s.len == len || hts_is_html_space((unsigned char) s.p[len]) ||
           s.p[len] == '/' || s.p[len] == '>'))
        return HTS_TRUE;
    }
  }
  return HTS_FALSE;
}

/* First start tag, if only a BOM, blanks, comments, declarations and one
   <html> precede it. */
static const char *first_content_tag(hts_span in) {
  hts_tag_page page = hts_tag_page_of(in);
  const char *p = in.p;
  const char *const end = in.p + in.len;
  hts_boolean html_seen = HTS_FALSE;

  if (hts_span_starts_with(in, hts_span_of("\xef\xbb\xbf")))
    p += 3;
  for (;;) {
    hts_tag tag;

    while (p < end && hts_is_html_space(*p))
      p++;
    // text first may be JSON or a script served as text/html
    if (p == end || *p != '<' || !hts_tag_read(&page, p, &tag) || tag.cut)
      return NULL;
    if (tag.kind == HTS_TAG_START && !hts_tag_is(&tag, "html"))
      return p;
    if (tag.kind == HTS_TAG_END || (tag.kind == HTS_TAG_START && html_seen))
      return NULL;
    if (tag.kind == HTS_TAG_START)
      html_seen = HTS_TRUE;
    p = tag.all.p + tag.all.len;
  }
}

/* Return the tag a page with no <head>, <body> or <meta> takes its HTTP
   charset meta before, or NULL when the page gets it as before. */
static const char *headless_meta_at(const htsblk *const r) {
  const hts_span body = hts_span_at(r->adr, (size_t) r->size);

  if (!strnotempty(r->charset) || !hts_streq_ci(r->contenttype, "text/html") ||
      page_names_head_tag(body))
    return NULL;
  return first_content_tag(body);
}

/* Open the tag the reader read at this '<', or the comment it opens, and emit
   the footer at the first <head>, <body> or <meta>, and at </html>. */
static void tag_enter(parse_state *const ps, httrackp *const opt,
                      const htsblk *const r, const int ptr,
                      char *const codebase, const hts_tag *const tag) {
  ps->tag.sri = sri_span(tag);
  ps->tag.sri_drop = HTS_FALSE;
  ps->tag.sri_at = ps->tag.sri_end = 0;
  ps->tag.intag_start = ps->html;
  ps->tag.intag_name = ps->html + 1;
  ps->tag.intag_start_valid = 1;
  ps->tag.cur = *tag;
  ps->tag.rest = tag->attrs;
  ps->tag.seen = 0;
  codebase[0] = '\0'; // a codebase belongs to one tag
  ps->tag.as_text = in_text_element(ps, r);
  if (!ps->tag.as_text)
    base_context_update(ps);

  if (tag_name_is(ps, "meta")) {
    const hts_boolean nofollow = meta_read(ps, opt);

    // a srcdoc's robots meta is not the page's
    if (nofollow && !ps->page.nofollow && !in_srcdoc(ps)) {
      hts_log_print(opt, LOG_WARNING,
                    "Link %s%s not scanned (follow robots meta tag)",
                    adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
      ps->page.nofollow = 1; // follow no link of this page
    }
  }

  // called outside the getmode test, as it keeps rcdata_close current
  const hts_boolean rcdata = in_rcdata_element(ps, r);
  const hts_boolean headless = ps->page.headless_meta_at != NULL &&
                               ps->tag.cur.all.p == ps->page.headless_meta_at;

  // a footer inside <title> or <textarea> would show as text, and a srcdoc
  // gets none
  if ((opt->getmode & HTS_GETMODE_HTML) && (!rcdata || headless) &&
      !in_srcdoc(ps)) {
    int p = 0;
    switch (ps->page.emited_footer) {
    case 0:
      // emit footer and charset early, at the first <head>, <body> or <meta>,
      // or at headless_meta_at
      // FIXME: this emits before <head> rather than inside it
      if (headless || tag_read_is(ps, HTS_TAG_START, "head") ||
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
  if (tag->kind == HTS_TAG_COMMENT) {
    ps->script.incomment = 1;
    ps->tag.intag_start_valid = 0;
  } else {
    ps->tag.open = HTS_TRUE;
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

/* Leave the tag, entering the script or style body it opens. Does the loop
   step onto the byte after the '>'? */
static hts_boolean tag_leave(parse_state *const ps, const httrackp *const opt,
                             const htsblk *const r) {
  const char *const page_end = r->adr + r->size;
  const char *const gt = ps->tag.cur.all.p + ps->tag.cur.all.len - 1;
  hts_boolean step, css = HTS_FALSE;
  const char *body_end = NULL;

  if (ps->tag.cur.cut) { // no '>' to step to: the tag stays open
    parse_jump(ps, r, page_end);
    return HTS_TRUE;
  }
  ps->tag.open = HTS_FALSE;
  step = ps->html <= gt; // a bare value may end on the '>'
  if (step)
    parse_jump(ps, r, gt);
  css = !tag_name_is(ps, "script");
  if (!css || tag_name_is(ps, "style"))
    body_end = raw_text_end(gt + 1, page_end, css);

  // enter the script or style body only now, once its src= is parsed; a
  // "/>" with no end tag before the next start tag is <svg> content: no body
  if (body_end != NULL &&
      (gt[-1] != '/' ||
       (body_end != page_end &&
        !raw_text_tag_in(gt + 1, body_end, css ? "<style" : "<script")))) {
    ps->script.inscript_name = css ? "style" : "script";
    ps->script.incss = css ? 1 : 0;
    ps->script.body_end = body_end;
    ps->script.inscript = 1;
    script_state_reset(ps, gt + 1);
    ps->script.js_literals = script_tag_is_js(&ps->tag.cur);
    ps->script.template_body = !css && !ps->script.js_literals;
    ps->script.cdata_seen = gt + 1;
    ps->script.in_cdata = HTS_FALSE;
    if (!css && script_tag_is_module(&ps->tag.cur))
      hts_engine_of(opt)->needs_server.module_scripts++;
    // the body is code, so the tag start is spent
    ps->tag.intag_start_valid = 0;
    if (opt->parsedebug) {
      sink_add(&ps->sink, "<@@ inscript @@>");
    }
  }
  return step;
}

/* End the comment at this '>' when a browser would. */
static void comment_close(parse_state *const ps, const htsblk *const r) {
  // the comment ends here, at "-->" or at "--!>"
  if (comment_ends_at(ps->html, ps->tag.intag_start)) {
    ps->script.incomment = 0;
    ps->tag.intag_start_valid = 0;
    ps->tag.intag_name = NULL;
  }
#if GT_ENDS_COMMENT
  /* wrong comment ending */
  else {
    // browsers accept <!-- foo > when no comment end follows in the page
    if (!ps->script.comment_unclosed && (ps->script.comment_close == NULL ||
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
      ps->script.incomment = 0;
      ps->tag.intag_start_valid = 0;
      ps->tag.intag_name = NULL;
    }
  }
#endif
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

  if (ptr > 0 && !ps->tag.open && !ps->script.inscript && !ps->page.in_media &&
      !ps->script.incomment && !ps->script.inscript_tag) {
    const char *const end = r->adr + r->size;

    if (html < end && *html != '<') {
      /* not strchr: the page may hold NUL bytes */
      const char *adr_next = html;

      while (adr_next < end && *adr_next != '<')
        adr_next++;
      if (adr_next < end)
        html = adr_next;
      else if (html - r->adr < r->size - 4 && r->size > 4)
        html = r->adr + r->size - 2; // no tag left: jump close to the end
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
      hts_note_stop(stre->exit_xh_);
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

/* Set the list flags of a link attribute: archive= and srcset= hold several
   URLs, and a data- value may be a template. */
static void attr_link_flags(parse_link *const lk, const char *const name) {
  lk->dataattr_p = strncmp(name, "data-", 5) == 0;
  /* A temporary hack to avoid archive=foo.jar,bar.jar */
  if (strcmp(name, "archive") == 0)
    lk->archivetag_p = 1;
  /* srcset: a comma-list of candidate URLs, each split out and rewritten
     below (#235, #236) */
  else if (strcmp(name, "srcset") == 0 || strcmp(name, "data-srcset") == 0)
    lk->srcset_p = 1;
}

/* Does s end with a backslash once a browser decodes its entities? In an
   attribute value that backslash escapes the quote after s. */
static hts_boolean value_ends_escaped(const hts_span s) {
  size_t amp = s.len, i;
  char tail[16];

  if (hts_span_last(s) == '\\')
    return HTS_TRUE;
  while (amp > 0 && s.p[amp - 1] != '&')
    amp--;
  if (amp == 0)
    return HTS_FALSE;
  i = amp;
  if (i < s.len && s.p[i] == '#') { // a browser needs no ';' after &#92
    const hts_boolean hex = i + 1 < s.len && (s.p[i + 1] | 0x20) == 'x';
    unsigned int code = 0, digits = 0;

    for (i += hex ? 2 : 1;
         i < s.len && (hex ? hts_isxdigit(s.p[i]) : hts_isdigit(s.p[i]));
         i++, digits++) {
      if (code <= 0x10FFFF) // more is no backslash, and cannot wrap
        code =
            code * (hex ? 16 : 10) +
            (unsigned int) (hts_isdigit(s.p[i]) ? s.p[i] - '0'
                                                : (s.p[i] | 0x20) - 'a' + 10);
    }
    return digits != 0 && code == '\\' &&
           (i == s.len || (i + 1 == s.len && s.p[i] == ';'));
  }
  // a named reference such as &bsol;
  if (!hts_span_copy(hts_span_at(s.p + amp - 1, s.len - amp + 1), tail,
                     sizeof(tail)))
    return HTS_FALSE; // too long to be one
  return hts_unescapeEntities(tail, HTS_BUF(tail)) == 0 &&
         strcmp(tail, "\\") == 0;
}

/* Is the cursor at the opening quote of a value -%P scans? */
static hts_boolean opens_dirty_value(const parse_state *const ps) {
  return ps->tag.dirty_end != NULL && ps->html + 1 == ps->tag.attr.value.p;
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
  if (ps->script.incomment && !ps->script.inscript)
    noparse = HTS_TRUE;

  if (!noparse) {
    if (!lk->p) {                                         // no link found yet
      if (ps->html != r->adr) {                           // past the first byte
        if ((*ps->html == '\"') || (*ps->html == '\'')) { // "xx.gif" 'xx.gif'
          // for example a="img.gif.. (handles comments)
          if (strchr("=(,", ps->doc.parseall_lastc)) {
            const char *a = ps->html + 1;
            const char stop = *ps->html; // " or '
            int count = 0;
            // in a string code opens, an escaped quote ends no link
            const hts_boolean code_string =
                pos_prev == INSCRIPT_START && ps->script.inscript;

            while ((*a) && (*a != '\'') && (*a != '\"') &&
                   (count < HTS_URLMAXSIZE)) {
              if (code_string && *a == '\\' && a[1] == stop)
                break;
              if (code_string && *a == '\\' && a[1] == '\\') {
                count++;
                a++;
              }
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
              if (strchr("),;>/+\r\n", c) || opens_dirty_value(ps)) {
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

                  // the value of a framework binding is code
                  if (opens_dirty_value(ps) &&
                      hts_attr_is_js_binding(ps->tag.attr.name.p,
                                             ps->tag.attr.name.p +
                                                 ps->tag.attr.name.len)) {
                    url_ok = HTS_FALSE;
                    hts_log_print(opt, LOG_DEBUG,
                                  "dirty parsing: binding "
                                  "attribute avoided");
                  }

                  // accept it, as an ordinary link
                  if (url_ok) {
                    lk->valid_p = 1;
                    lk->script_guess = ps->script.inscript &&
                                       ps->script.js_literals &&
                                       !ps->script.incss;
                    lk->module_base =
                        ps->script.inscript &&
                        hts_js_quote_is_module_relative(ps->html, a, r->adr);
                    // no import() or new URL() opens in a string or a comment
                    lk->module_specifier = lk->module_base &&
                                           pos_prev == INSCRIPT_START &&
                                           !ps->script.brackets.html_comment;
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
    ps->doc.parseall_lastc = *ps->html;
  }
}

/* Is c a byte RFC 3986 allows in a URL, brackets aside? */
static hts_boolean js_url_byte(unsigned char c) {
  return hts_isalnum(c) ||
         (c != '\0' && strchr("-._~:/?#@!$&'()*+,;=%", c) != NULL);
}

/* Is c a byte of a path segment? */
static hts_boolean js_path_byte(unsigned char c) {
  return hts_isalnum(c) || (c != '\0' && strchr("-._~%", c) != NULL);
}

/* A script string as js_note_unresolved() reads it. */
typedef struct js_literal {
  hts_span text;              /* between the quotes */
  hts_span prefix;            /* before the first ${, or the whole text */
  hts_span suffix;            /* after the last ${...}, or empty */
  hts_boolean subst;          /* holds a ${...} */
  hts_boolean url_bytes_only; /* outside ${...} */
  char after;                 /* first non-blank byte after the closing quote */
} js_literal;

/* Read the string whose quote is at q. HTS_FALSE when it does not close
   before end within HTS_URLMAXSIZE bytes, or holds a NUL. */
static hts_boolean js_read_literal(const char *const q, const char *const end,
                                   js_literal *const lit) {
  const char quote = *q;
  const char *const from = q + 1;
  const char *const limit =
      end - from > HTS_URLMAXSIZE ? from + HTS_URLMAXSIZE : end;
  const char *a = from;
  const char *first_subst = NULL;
  const char *last_subst_end = NULL;
  size_t depth = 0; // braces open in a ${...}

  lit->url_bytes_only = HTS_TRUE;
  for (; a < limit; a++) {
    const unsigned char c = (unsigned char) *a;

    if (c == '\0')
      return HTS_FALSE;
    if (depth != 0) { // code, whose own strings are read on their own
      if (c == '"' || c == '\'') { // a brace in a string closes nothing
        const char q2 = (char) c;

        for (a++; a < limit && *a != q2 && *a != '\0'; a++)
          if (*a == '\\')
            a++;
        if (a >= limit || *a == '\0')
          return HTS_FALSE;
      } else if (c == '{') {
        depth++;
      } else if (c == '}' && --depth == 0) {
        last_subst_end = a + 1;
      }
    } else if (c == (unsigned char) quote) {
      break;
    } else if (c == '\\') {
      lit->url_bytes_only = HTS_FALSE;
      a++;
    } else if (quote != '`' && (c == '\n' || c == '\r')) {
      return HTS_FALSE;
    } else if (quote == '`' && c == '$' && a + 1 < limit && a[1] == '{') {
      if (first_subst == NULL)
        first_subst = a;
      depth = 1;
      a++;
    } else if (!js_url_byte(c)) {
      lit->url_bytes_only = HTS_FALSE;
    }
  }
  if (a >= limit)
    return HTS_FALSE;
  lit->text = hts_span_between(from, a);
  lit->subst = first_subst != NULL;
  lit->prefix = lit->subst ? hts_span_between(from, first_subst) : lit->text;
  lit->suffix = last_subst_end != NULL ? hts_span_between(last_subst_end, a)
                                       : hts_span_at(a, 0);
  for (a++; a < end && is_taborspace(*a); a++)
    ;
  lit->after = a < end ? *a : '\0';
  return HTS_TRUE;
}

/* Does the static text before a substitution look like the start of a URL,
   as in "/img/", "./", "https://" or "static/js/"? */
static hts_boolean js_prefix_is_urlish(const hts_span p) {
  static const char *const starts[] = {"http://", "https://", "//",
                                       "./",      "../",      NULL};
  size_t i, slashes = 0;

  for (i = 0; starts[i] != NULL; i++)
    if (hts_span_starts_with(p, hts_span_of(starts[i])))
      return HTS_TRUE;
  if (p.len >= 2 && p.p[0] == '/')
    return js_path_byte((unsigned char) p.p[1]);
  // a relative path of two segments or more, ending in '/'
  if (p.len == 0 || !hts_isalnum((unsigned char) p.p[0]) ||
      p.p[p.len - 1] != '/')
    return HTS_FALSE;
  for (i = 0; i < p.len; i++) {
    if (p.p[i] == '/')
      slashes++;
    else if (!js_path_byte((unsigned char) p.p[i]))
      return HTS_FALSE;
  }
  return slashes >= 2;
}

/* Does the static text after a substitution end in a known extension, as in
   ".chunk.js" or "/b.png?v=1"? */
static hts_boolean js_suffix_has_ext(httrackp *const opt, const hts_span s) {
  char name[HTS_URLMAXSIZE + 1];
  const size_t len = hts_span_find_any(s, "?#");
  const char *dot;

  if (!hts_span_copy(hts_span_at(s.p, len), name, sizeof(name)))
    return HTS_FALSE;
  dot = strrchr(name, '.');
  return dot != NULL && dot[1] != '\0' && strchr(dot, '/') == NULL &&
         (is_knowntype(opt, name) || is_dyntype(hts_span_of(dot + 1)));
}

/* Is the argument of a dynamic import() at p something other than a plain
   string, as in import(name)? Sets arg to it. */
static hts_boolean js_read_import(const char *const p, const char *const end,
                                  const char *const buffer,
                                  hts_span *const arg) {
  const char *a = p + 6;
  const char *from;
  size_t depth = 1;

  if (end - p < 8 || strncmp(p, "import", 6) != 0 ||
      js_glues_keyword(p, buffer))
    return HTS_FALSE;
  while (a < end && is_realspace(*a))
    a++;
  if (a >= end || *a != '(')
    return HTS_FALSE;
  for (a++; a < end && is_realspace(*a); a++)
    ;
  if (a >= end || strchr("'\"`)", *a) != NULL)
    return HTS_FALSE;
  from = a;
  const char *const limit =
      end - from > HTS_URLMAXSIZE ? from + HTS_URLMAXSIZE : end;

  for (; a < limit; a++) {
    if (*a == '\0' || *a == ';' || *a == '\n' || *a == '\r')
      return HTS_FALSE;
    if (*a == '"' || *a == '\'' ||
        *a == '`') { // a ')' in a string ends nothing
      const char q = *a;

      for (a++; a < limit && *a != q && *a != '\0' && *a != '\n' && *a != '\r';
           a++)
        if (*a == '\\')
          a++;
      if (a >= limit || *a != q)
        return HTS_FALSE;
    } else if (*a == '(') {
      depth++;
    } else if (*a == ')' && --depth == 0) {
      break;
    }
  }
  if (a >= limit || *a != ')')
    return HTS_FALSE;
  *arg = hts_span_between(from, a);
  return HTS_TRUE;
}

/* What a js_unresolved line reports. An empty span is left out of it. */
typedef struct js_found {
  const char *kind;
  hts_span text;
  hts_span prefix;
  hts_span suffix;
} js_found;

/* Write the js_unresolved line of F, whose string starts at ps->html. BASE
   is the <base href>, or empty. Never changes the parse. */
static void js_emit_unresolved(parse_state *const ps, httrackp *const opt,
                               const htsblk *const r, const int ptr,
                               const char *const base,
                               const js_found *const f) {
  char BIGSTK file[HTS_URLMAXSIZE * 2];
  char BIGSTK pre[HTS_URLMAXSIZE + 1] = "";
  char BIGSTK suf[HTS_URLMAXSIZE + 1] = "";
  char BIGSTK prefix_url[HTS_URLMAXSIZE * 2];
  lien_adrfil BIGSTK af;
  lien_adrfil BIGSTK page;
  const char *const at = ps->html;
  const char *p;
  hts_js_unresolved e = {
      .kind = f->kind, .text = f->text, .prefix = pre, .suffix = suf};

  // a repeat, or a line past a cap, is only counted
  if (!hts_events_js_wanted(opt, f->kind, f->text, ps->page.js_lines)) {
    hts_events_js_unresolved(opt, &e, &ps->page.js_lines);
    return;
  }
  // count from the last event, so the page is read once; CR, LF, CRLF end a
  // line
  if (ps->page.js_scan_at == NULL) {
    ps->page.js_scan_at = ps->page.js_line_at = r->adr;
    ps->page.js_line = 1;
  }
  assertf(at >= ps->page.js_scan_at);
  for (p = ps->page.js_scan_at; p < at; p++) {
    if (*p == '\n' || (*p == '\r' && p[1] != '\n')) {
      ps->page.js_line++;
      ps->page.js_line_at = p + 1;
    }
  }
  ps->page.js_scan_at = at;
  hts_link_url_nologin(heap_adr(opt, ptr), heap_fil(opt, ptr), HTS_BUF(file));
  e.file = file;
  e.line = ps->page.js_line;
  e.col = (LLint) (at - ps->page.js_line_at) + 1;
  // a string is shorter than HTS_URLMAXSIZE, so neither copy clips
  if (f->prefix.len != 0)
    (void) !hts_span_copy(f->prefix, pre, sizeof(pre));
  if (f->suffix.len != 0)
    (void) !hts_span_copy(f->suffix, suf, sizeof(suf));
  // a page's <base href> applies; no guess for a relative prefix, because
  // a module resolves it on its own
  if (base[0] == '\0' || ident_url_absolute(base, &page) < 0) {
    (void) !hts_buf_cpy_clip(HTS_BUF(page.adr), heap_adr(opt, ptr));
    (void) !hts_buf_cpy_clip(HTS_BUF(page.fil), heap_fil(opt, ptr));
  }
  if ((pre[0] == '/' || hts_starts_with_ci(pre, "http://") ||
       hts_starts_with_ci(pre, "https://")) &&
      ident_url_relatif(pre, page.adr, page.fil, &af) >= 0) {
    hts_link_url_nologin(af.adr, af.fil, HTS_BUF(prefix_url));
    e.prefix_url = prefix_url;
  }
  hts_events_js_unresolved(opt, &e, &ps->page.js_lines);
}

/* The quote that opens a string in state POS, or '\0' outside a string. */
static char js_quote_of(const INSCRIPT pos) {
  return pos == INSCRIPT_INQUOTE    ? '\''
         : pos == INSCRIPT_INQUOTE2 ? '"'
         : pos == INSCRIPT_TEMPLATE ? '`'
                                    : '\0';
}

/* Under --events, report a string script code opens at this byte, where no
   link was taken. Reads only, so the mirror never changes. */
static void js_note_unresolved(parse_state *const ps, httrackp *const opt,
                               const htsblk *const r, const int ptr,
                               const char *const base) {
  const char *const end = r->adr + r->size;
  const char quote = js_quote_of(ps->script.inscript_state_pos);
  const char *const last = ps->script.brackets.last;
  js_found f = {.kind = NULL};
  js_literal lit;
  hts_boolean urlish;

  if (!ps->script.js_literals || ps->script.incss || ps->script.inscript_tag ||
      ps->script.inscriptgen || ps->script.brackets.html_comment ||
      in_srcdoc(ps))
    return;
  if (ps->script.inscript_state_pos == INSCRIPT_START) {
    f.kind = "import";
    if (*ps->html == 'i' &&
        js_read_import(ps->html, end, ps->script.body, &f.text))
      js_emit_unresolved(ps, opt, r, ptr, base, &f);
    return;
  }
  // a quote, not the '}' that goes back into a template
  if (quote == '\0' || *ps->html != quote ||
      !js_read_literal(ps->html, end, &lit) || !lit.url_bytes_only)
    return;
  f.text = lit.text;
  if (lit.subst) {
    f.kind = "template";
    f.prefix = lit.prefix;
    f.suffix = lit.suffix;
    urlish =
        js_prefix_is_urlish(lit.prefix) || js_suffix_has_ext(opt, lit.suffix);
  } else {
    urlish = js_prefix_is_urlish(lit.text) || js_suffix_has_ext(opt, lit.text);
    if (last != NULL && *last == '+') { // the tail of a concatenation
      f.kind = "concat";
      f.suffix = lit.text;
      // a bare ".js" says nothing of where, and one line would stand for all
      urlish = urlish && hts_span_find(lit.text, '/') < lit.text.len;
    } else if (lit.after == '+') { // the head of a concatenation
      f.kind = "concat";
      f.prefix = lit.text;
    } else {
      f.kind = "context";
      f.prefix = lit.text;
      urlish =
          urlish || hts_dirty_link_is_url(opt, lit.text, lit.after, HTS_TRUE);
    }
  }
  if (urlish)
    js_emit_unresolved(ps, opt, r, ptr, base, &f);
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
  // an event handler's string must close inside its value
  const char *const end =
      ps->script.inscript_tag ? ps->script.handler_value_end : r->adr + r->size;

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

/* In HTML a script writes, as in document.write("..."): find an attribute
   holding a link by its word. The reader does not read these strings yet. */
static HTS_ALWAYS_INLINE void detect_written_attr(parse_state *const ps,
                                                  parse_link *const lk) {
  const char prev = ps->html[-1];
  const hts_attr *at;

  // past this gate a name follows a blank or '<', so no match rechecks it
  if (prev != '<' && (!is_space(prev) || prev == '\v'))
    return;
  lk->p = __rech_tageq(ps->html, "href");
  if (lk->p != 0) {
    if (tag_name_is(ps, "base")) // never the page's base
      lk->p = 0;
    return;
  }
  at = hts_attr_match(ps->html, prev, HTS_FALSE, &lk->p);
  if (at != NULL) {
    switch (at->kind) {
    case HTS_ATTR_LINK:
      attr_link_flags(lk, at->name);
      break;
    case HTS_ATTR_REFRESH: // a link only in the refresh <meta> of the page
      lk->p = 0;
      break;
    case HTS_ATTR_LEAVE:
      lk->p_nocatch = 1;
      break;
    case HTS_ATTR_HOTSPOT:
    case HTS_ATTR_EVENT:
    case HTS_ATTR_STYLE:
      break;
    }
    return;
  }
  lk->p = __rech_tageq(ps->html, "code");
  if (lk->p == 0 && __rech_tageq(ps->html, "codebase") != 0)
    lk->p = -1; // stop looking
}

/* Return the hts_attrs row named name, or NULL. A hotspot name may end in
   digits. hts_attr_match reads raw text instead, as a script writes it. */
static const hts_attr *attr_row(const hts_span name) {
  int i;

  for (i = 0; hts_attrs[i].name != NULL; i++) {
    const hts_attr *const at = &hts_attrs[i];
    const hts_span row = hts_span_of(at->name);

    if (at->kind == HTS_ATTR_HOTSPOT) {
      size_t j = row.len;

      if (!hts_span_starts_with_ci(name, row))
        continue;
      while (j < name.len && hts_isdigit((unsigned char) name.p[j]))
        j++;
      if (j == name.len)
        return at;
    } else if (hts_span_eq_ci(name, row)) {
      return at;
    }
  }
  return NULL;
}

/* Is name an event handler the table lacks: "on", an upper-case letter, then
   letters only, as onTouchStart? */
static hts_boolean is_event_name(const hts_span name) {
  size_t i;

  if (name.len < 3 || name.len >= 64 || name.p[0] != 'o' || name.p[1] != 'n' ||
      !isUpperLetter(name.p[2]))
    return HTS_FALSE;
  for (i = 3; i < name.len; i++) {
    if (!hts_isalpha((unsigned char) name.p[i]))
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Bits of tag.seen: one per hts_attrs row, then these names. */
enum {
  SEEN_HREF = sizeof(hts_attrs) / sizeof(hts_attrs[0]) - 1,
  SEEN_XMLBASE,
  SEEN_CODE,
  SEEN_CODEBASE,
  SEEN_SRCDOC,
  SEEN_BITS
};

HTS_STATIC_ASSERT(SEEN_BITS <= 64, seen_bits);

/* Return the tag.seen bit of the attribute last read, whose row is row, or -1
   when it has no role. A hotspot row has no bit: hotspot1 is not hotspot2. */
static int attr_role_bit(const parse_state *const ps,
                         const hts_attr *const row) {
  if (row != NULL)
    return row->kind == HTS_ATTR_HOTSPOT ? -1 : (int) (row - hts_attrs);
  if (attr_is(ps, "href"))
    return SEEN_HREF;
  if (attr_is(ps, "xml:base"))
    return SEEN_XMLBASE;
  if (attr_is(ps, "code"))
    return SEEN_CODE;
  if (attr_is(ps, "codebase"))
    return SEEN_CODEBASE;
  if (attr_is(ps, "srcdoc"))
    return SEEN_SRCDOC;
  return -1;
}

/* Is the role bit set in the tag's seen mask? */
static hts_boolean tag_seen(const parse_state *const ps, const int bit) {
  return (ps->tag.seen & ((uint64_t) 1 << bit)) != 0;
}

/* Set or clear the role bit in the tag's seen mask. */
static void tag_mark(parse_state *const ps, const int bit,
                     const hts_boolean seen) {
  if (seen)
    ps->tag.seen |= (uint64_t) 1 << bit;
  else
    ps->tag.seen &= ~((uint64_t) 1 << bit);
}

/* Enter the event handler or style= value of the attribute last read: the
   loop reads it as script up to the value's end. */
static void handler_enter(parse_state *const ps, const httrackp *const opt,
                          const htsblk *const r, const hts_boolean css) {
  const hts_tag_attr *const at = &ps->tag.attr;

  parse_jump(ps, r, at->value.p - 1); // the loop steps to the value
  ps->script.handler_value_end = hts_span_end(at->value);
  ps->script.inscript_name = "";
  ps->script.incss = css;
  ps->script.inscript = ps->script.inscript_tag = 1;
  script_state_reset(ps, at->value.p);
  ps->script.brackets.entities = HTS_TRUE;
  if (opt->parsedebug) {
    sink_add(&ps->sink, "<@@ inscript @@>");
  }
}

/* Under -%P, read the value of an attribute with no role for quoted strings,
   unless its name never holds a link. */
static void dirty_value_enter(parse_state *const ps, const httrackp *const opt,
                              const htsblk *const r) {
  const hts_tag_attr *const at = &ps->tag.attr;

  if (!opt->parseall || (opt->parsejava & HTSPARSE_NO_AGGRESSIVE) != 0 ||
      at->value.len == 0 || // no string to find
      hts_dirty_attr_refused(at->name.p, at->name.p + at->name.len) != NULL)
    return;
  // start one byte before the value, and tell the scan a '=' came last
  parse_jump(ps, r, at->value.p - 1);
  ps->tag.dirty_end = hts_span_end(at->value);
  ps->doc.parseall_lastc = '=';
}

/* An applet tag is swapped only when its '>' lies this close to the cursor. */
enum { APPLET_WINDOW = 1000 };

/* Is c whitespace to HTML? Unlike isspace(), \v is not. */
static hts_boolean html_space(const char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
}

/* Rotate the bytes of p: head, one blank, then moved bytes become moved,
   then head, with the blank between them or after head. */
static void rotate_attrs(char *const p, const size_t head, const size_t moved,
                         const hts_boolean blank_between) {
  char tempo[APPLET_WINDOW];

  assertf(head < sizeof(tempo));
  memcpy(tempo, p, head);
  memmove(p, p + head + 1, moved);
  if (blank_between) {
    p[moved] = ' ';
    memcpy(p + moved + 1, tempo, head);
  } else {
    memcpy(p + moved, tempo, head);
    p[moved + head] = ' ';
  }
}

/* Move an applet's first codebase= before its code=, at the cursor. The
   other attributes keep their order. Did it move? */
static hts_boolean applet_swap(parse_state *const ps, const htsblk *const r) {
  hts_span rest = hts_span_at(
      ps->html,
      hts_min_size(APPLET_WINDOW, (size_t) (r->adr + r->size - ps->html)));
  const char *const end = rest.p + rest.len;
  const char *a = NULL, *a_end = NULL; // the first codebase= attribute
  hts_boolean valued = HTS_FALSE;      // the first codebase= has a value
  hts_tag_attr at;

  while (hts_tag_attr_next(&rest, &at)) {
    if (a == NULL && hts_span_eq_ci(at.name, hts_span_of("codebase"))) {
      a = at.name.p;
      a_end = rest.p;
      valued = at.quote != HTS_TAG_NO_VALUE;
    }
  }
  // the walk stops at the '>', at the '/' of "/>", or at end
  const char *const gt = hts_span_first(rest) == '/' ? rest.p + 1 : rest.p;
  // the swap drops the byte before codebase=, so it must be a blank
  if (a == NULL || !valued || !html_space(a[-1]) || gt >= end)
    return HTS_FALSE;

  const size_t offset = ps->html - r->adr;
  const size_t head = a - ps->html - 1, moved = a_end - a;
  /* after a quoted codebase= may come '/' or a name, which an unquoted code=
     value would take in: the blank goes after code= then */
  const hts_boolean blank_between = html_space(*a_end) || *a_end == '>';

  rotate_attrs(&r->adr[offset], head, moved, blank_between);
  if (ps->served != NULL) // swap the served bytes alike
    rotate_attrs(ps->served + offset, head, moved, blank_between);
  // read the tag again, on from the codebase=
  const hts_boolean read =
      hts_tag_read(&ps->tag.page, ps->tag.cur.all.p, &ps->tag.cur);

  assertf(read); // the name before the cursor did not move
  ps->doc.fetch_tag.name = NULL;
  ps->tag.rest = hts_span_between(ps->html, hts_span_end(ps->tag.cur.attrs));
  return HTS_TRUE;
}

/* Is the open tag an applet read as one? Not in a srcdoc, whose decoded bytes
   an applet swap would move away from the page's. */
static hts_boolean is_applet(const parse_state *const ps) {
  return tag_name_is(ps, "applet") && !in_srcdoc(ps);
}

/* Is a reference that decodes to C ('\0' unless ASCII) decoded in a srcdoc? Not
   text after a byte >= 0x80 (AFTER_HIGH), which that byte could take as its
   trail; it stays as written. */
static hts_boolean ref_may_decode(const char c, const hts_boolean after_high) {
  if (c == '\0')
    return HTS_FALSE;
  // markup decodes, as the tags and comment ends around it need it
  return !after_high || html_space(c) || strchr("\"&'-/<=>", c) != NULL;
}

/* Decode the value of f into f->doc as a browser decodes an attribute value,
   noting where each reference was. Returns HTS_FALSE when memory runs out. */
static hts_boolean srcdoc_decode(srcdoc_frame *const f) {
  const hts_span v = f->value;
  hts_boolean after_high = HTS_FALSE; // a byte >= 0x80, then only kept refs
  size_t i = 0;

  while (i < v.len) {
    const char *const amp = memchr(v.p + i, '&', v.len - i);
    const size_t plain = amp != NULL ? (size_t) (amp - v.p) - i : v.len - i;
    size_t n;

    // room for the plain bytes, a reference and the NUL
    if (!TypedArrayReserve(f->doc, plain + HTML_REF_MAX + 1))
      return HTS_FALSE;
    TypedArrayAppend(f->doc, v.p + i, plain);
    i += plain;
    if (i == v.len)
      break;
    if (plain != 0)
      after_high = (unsigned char) v.p[i - 1] >= 0x80;
    const hts_span ref_at =
        hts_span_at(v.p + i, hts_min_size(v.len - i, HTML_REF_MAX));
    const char c = html_ref_char(ref_at, v.len - i <= HTML_REF_MAX, &n);

    if (ref_may_decode(c, after_high)) {
      const srcdoc_ref ref = {
          .dec = TypedArraySize(f->doc), .dec_len = 1, .enc = i, .enc_len = n};

      if (!TypedArrayPush(f->refs, ref))
        return HTS_FALSE;
      TypedArrayAppend(f->doc, &c, 1);
      i += n;
      after_high = HTS_FALSE;
    } else if (n != 0) { // a reference kept
      TypedArrayAppend(f->doc, v.p + i, n);
      i += n;
    } else { // a bare '&'
      TypedArrayAppend(f->doc, v.p + i, 1);
      i++;
      after_high = HTS_FALSE;
    }
  }
  return TypedArrayPush(f->doc, '\0');
}

/* Copy f->doc to f->doc_served with the bytes of its value taken from SERVED,
   the value as served. Returns HTS_FALSE when memory runs out. */
static hts_boolean srcdoc_served_twin(srcdoc_frame *const f,
                                      const char *const served) {
  const size_t size = TypedArraySize(f->doc);
  size_t dec = 0, enc = 0, k;

  f->doc_served = malloct(size);
  if (f->doc_served == NULL)
    return HTS_FALSE;
  memcpy(f->doc_served, TypedArrayElts(f->doc), size);
  for (k = 0; k < TypedArraySize(f->refs); k++) {
    const srcdoc_ref *const ref = &TypedArrayElts(f->refs)[k];

    memcpy(f->doc_served + dec, served + enc, ref->dec - dec);
    dec = ref->dec + ref->dec_len;
    enc = ref->enc + ref->enc_len;
  }
  memcpy(f->doc_served + dec, served + enc, size - 1 - dec);
  return HTS_TRUE;
}

/* Read the srcdoc value just read as a document of its own when a browser
   loads it, from its first decoded byte. Was it entered? */
static hts_boolean srcdoc_enter(parse_state *const ps, htsblk *const r,
                                const char *const base) {
  const hts_tag_attr *const at = &ps->tag.attr;
  srcdoc_frame f = {.value = at->value, .quote = at->quote};

  if (!tag_name_is(ps, "iframe") || ps->tag.cur.cut || ps->tag.as_text ||
      ps->doc.foreign_depth > 0 ||
      TypedArraySize(ps->frames) >= SRCDOC_MAX_DEPTH ||
      !TypedArrayReserve(ps->frames, 1))
    return HTS_FALSE;
  if (!srcdoc_decode(&f) ||
      (ps->served != NULL &&
       !srcdoc_served_twin(&f, served_at(ps->served, r, at->value.p)))) {
    srcdoc_frame_free(&f);
    return HTS_FALSE;
  }
  parse_jump(ps, r, at->value.p);
  f.outer.adr = r->adr;
  f.outer.size = r->size;
  f.outer.served = ps->served;
  f.outer.tag = ps->tag;
  f.outer.script = ps->script;
  f.outer.doc = ps->doc;
  strlcpybuff(f.outer.base, base, sizeof(f.outer.base));
  TypedArrayTail(ps->frames) = f; // reserved above
  TypedArraySize(ps->frames)++;

  r->adr = TypedArrayElts(f.doc);
  r->size = (LLint) TypedArraySize(f.doc) - 1;
  ps->html = ps->lastsaved = r->adr;
  ps->served = f.doc_served;
  ps->tag = (parse_tag) {
      .intag_start = r->adr,
      .page = hts_tag_page_of(hts_span_at(r->adr, (size_t) r->size))};
  // a new document; the script arrays are shared
  ps->script = (parse_script) {.inscript_state_pos = INSCRIPT_START,
                               .substs = ps->script.substs,
                               .brackets.open = ps->script.brackets.open,
                               .js_literals = HTS_TRUE,
                               .body = r->adr,
                               .body_end = r->adr};
  ps->doc = (parse_doc) {.link_frame = -1};
  return HTS_TRUE;
}

/* At the end of a srcdoc read as a document, go back to the document around
   it, at the value's end, and to its base. Was one left? */
static hts_boolean srcdoc_leave(parse_state *const ps, htsblk *const r,
                                const hts_buf base) {
  srcdoc_frame *f;

  if (!in_srcdoc(ps))
    return HTS_FALSE;
  srcdoc_escape_tail(ps);
  f = &TypedArrayAt(ps->frames, TypedArraySize(ps->frames) - 1);
  r->adr = f->outer.adr;
  r->size = f->outer.size;
  ps->served = f->outer.served;
  ps->tag = f->outer.tag;
  // the script arrays are shared, and the tag holding the srcdoc has none open
  f->outer.script.substs = ps->script.substs;
  f->outer.script.brackets.open = ps->script.brackets.open;
  ps->script = f->outer.script;
  TypedArraySize(ps->script.substs) = 0;
  TypedArraySize(ps->script.brackets.open) = 0;
  ps->doc = f->outer.doc;
  hts_buf_cpy(base, f->outer.base);
  ps->html = ps->lastsaved = hts_span_end(f->value);
  srcdoc_frame_free(f);
  TypedArraySize(ps->frames)--;
  return HTS_TRUE;
}

/* Set up the link, script or -%P scan of the attribute last read. Returns
   whether the loop steps one byte, which it does not after an applet swap. */
static hts_boolean on_attr(parse_state *const ps, parse_link *const lk,
                           const httrackp *const opt, htsblk *const r,
                           const char *const base) {
  const hts_tag_attr *const at = &ps->tag.attr;
  const hts_attr *const row = attr_row(at->name);
  const int bit = attr_role_bit(ps, row);

  if (ps->tag.sri.len != 0 && at->name.p >= ps->tag.sri.p &&
      at->name.p < hts_span_end(ps->tag.sri))
    return HTS_TRUE; // a hash, never a link
  if (bit >= 0) {
    if (tag_seen(ps, bit)) // a browser reads only the first, copy this one
      return HTS_TRUE;
    tag_mark(ps, bit, HTS_TRUE);
  }
  if (bit == SEEN_HREF && tag_name_is(ps, "base")) {
    if (base_inert(ps)) {
      lk->base_unused = HTS_TRUE;
    } else {
      lk->base_unused = ps->doc.base_seen; // the first one wins, even empty
      lk->base_in_srcdoc = in_srcdoc(ps);
      ps->doc.base_seen = HTS_TRUE;
    }
  }
  if (at->quote == HTS_TAG_NO_VALUE) // no value, nothing to read
    return HTS_TRUE;
  if (attr_is(ps, "href")) {
    if (tag_name_is(ps, "base"))
      lk->p_type = HTS_LINK_BASE;
  } else if (attr_is(ps, "xml:base")) {
    lk->p_type = HTS_LINK_BASE;
    lk->p_xmlbase = HTS_TRUE;
  } else if (row != NULL) {
    switch (row->kind) {
    case HTS_ATTR_LINK:
      attr_link_flags(lk, row->name);
      break;
    case HTS_ATTR_HOTSPOT:
      break;
    case HTS_ATTR_REFRESH: // <meta http-equiv="Refresh" content="3;URL=a.html">
      if (at->name.p != ps->tag.refresh_at) {
        dirty_value_enter(ps, opt, r);
        return HTS_TRUE;
      }
      lk->p_searchMETAURL = 1;
      break;
    case HTS_ATTR_LEAVE: // rewrite the link, never capture it
      lk->p_nocatch = 1;
      break;
    case HTS_ATTR_EVENT:
    case HTS_ATTR_STYLE:
      handler_enter(ps, opt, r, row->kind == HTS_ATTR_STYLE);
      return HTS_TRUE;
    }
  } else if (is_event_name(at->name)) {
    handler_enter(ps, opt, r, HTS_FALSE /* script, not css */);
    return HTS_TRUE;
  } else if (attr_is(ps, "code")) { // a Java applet; elsewhere a plain link
    if (is_applet(ps)) {
      // the codebase must be written before it, unless one was read already
      if (!tag_seen(ps, SEEN_CODEBASE) && applet_swap(ps, r)) {
        tag_mark(ps, SEEN_CODE, HTS_FALSE); // this code= is read again
        return HTS_FALSE;
      }
      lk->p_type = HTS_LINK_APPLET_CODE;
      lk->add_class = 1; // add .class if missing
    }
  } else if (attr_is(ps, "codebase")) {
    // rewritten but not fetched, even when the .class is skipped
    if (!is_applet(ps)) {
      dirty_value_enter(ps, opt, r);
      return HTS_TRUE;
    }
    lk->p_type = HTS_LINK_CODEBASE;
  } else if (attr_is(ps, "srcdoc") && srcdoc_enter(ps, r, base)) {
    return HTS_FALSE; // the loop reads the decoded value from its first byte
  } else {
    dirty_value_enter(ps, opt, r);
    return HTS_TRUE;
  }
  // a link: href, xml:base, a table link or hotspot, refresh, code, codebase
  lk->p = (int) (at->value.p - ps->html);
  lk->value_end = hts_span_end(at->value);
  return HTS_TRUE;
}

/* In an open tag: let -%P scan a value, read the next attribute, or leave.
   Returns whether the loop steps one byte. */
static hts_boolean tag_step(parse_state *const ps, parse_link *const lk,
                            const httrackp *const opt, htsblk *const r,
                            const char *const base) {
  if (ps->tag.dirty_end != NULL) {
    if (ps->html < ps->tag.dirty_end) // the dirty scan reads this byte
      return HTS_TRUE;
    ps->tag.dirty_end = NULL;
  }
  if (!hts_tag_attr_next(&ps->tag.rest, &ps->tag.attr))
    return tag_leave(ps, opt, r);
  parse_jump(ps, r, ps->tag.attr.name.p);
  return on_attr(ps, lk, opt, r, base);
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
      // the end tag is read as any other, so only its own '>' closes it
      const hts_boolean read =
          hts_tag_read(&ps->tag.page, ps->html - 1, &ps->tag.cur);

      assertf(read); // raw_text_end() found a tag here
      ps->tag.open = HTS_TRUE;
      ps->tag.rest = ps->tag.cur.attrs;
      ps->tag.intag_start = ps->html - 1;
      ps->tag.intag_name = ps->html;
      ps->tag.intag_start_valid = 1;
      if (opt->parsedebug) {
        sink_add(&ps->sink, "<@@ /inscript @@>");
      }
    }
  } else if (ps->script.inscript_state_pos == INSCRIPT_START) {
    /* Script analyzing: foo="url", foo("url"), foo(url),
       foo "url" */
    hts_js_link jslink;

    if (hts_js_scan_link(opt, ps->html, r->adr, ps->script.inscript_tag,
                         attr_quote(&ps->tag.attr), ps->script.incss,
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
      // a page can never stand in for a module
      lk->script_guess = jslink.is_module;
      lk->module_specifier =
          jslink.is_module && !ps->script.brackets.html_comment;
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

/* Write codebase= and the tag up to P_FLUSH, and leave the class file name in
   TEMPO. A non-NULL ADR makes codebase absolute. *DOTS counts '.' made '/'. */
static void emit_applet_codebase(parse_state *const ps, httrackp *const opt,
                                 const htsblk *const r, const hts_buf tempo,
                                 int *const dots, const char *const p_flush,
                                 const char *const adr) {
  char BIGSTK tempo_pat[HTS_URLMAXSIZE * 2];
  char *a = strrchr(tempo.p, '/');

  tempo_pat[0] = '\0';
  // turn '/' back into '.' in the class name
  for (; *dots > 0 && a != NULL; (*dots)--) {
    *a = '.';
    a = strrchr(tempo.p, '/');
  }
  if (*dots > 0) {
    hts_log_print(opt, LOG_WARNING,
                  "Error: can not rewind java path %s, check html code",
                  tempo.p);
  }
  if (a != NULL) {
    hts_buf_catn(HTS_BUF(tempo_pat), tempo.p, (size_t) (a - tempo.p) + 1);
    memmove(tempo.p, a + 1, strlen(a + 1) + 1);
  }
  if (strnotempty(tempo_pat)) {
    sink_add(&ps->sink, "codebase=\"");
    if (adr != NULL) {
      sink_add_absolute_url(&ps->sink, adr, tempo_pat, opt->passprivacy,
                            HTS_TRUE);
    } else {
      sink_add_htmlescaped(&ps->sink, tempo_pat);
    }
    sink_add(&ps->sink, "\" ");
  }
  // the page picks this span's width, so it goes to the growable output
  if (p_flush > ps->lastsaved) {
    sink_add_page(ps, r, ps->lastsaved,
                  ps->lastsaved +
                      htssafe_strnlen_(ps->lastsaved,
                                       (size_t) (p_flush - ps->lastsaved)));
  }
}

/* Did the guess FIL fail? It did when REPLY is an error, or when REPLY is a
   page and FIL names a known non-page. A redirect the wait did not follow is a
   hit. */
static hts_boolean script_guess_missed(httrackp *const opt,
                                       const char *const fil,
                                       const hts_delayed_reply *const reply) {
  return (reply->statuscode != 0 && HTTP_IS_ERROR(reply->statuscode)) ||
         (!HTTP_IS_REDIRECT(reply->statuscode) && ishtml(opt, fil) == 0 &&
          (hts_streq_ci(reply->contenttype, "text/html") ||
           hts_streq_ci(reply->contenttype, "application/xhtml+xml")));
}

/* Should an update ask the server again for the guess AF, rather than take its
   type from the cache? It should unless the cache holds a hit. */
static hts_boolean script_guess_asked_again(httrackp *const opt,
                                            cache_back *const cache,
                                            const lien_adrfil *const af) {
  htsblk cached;
  hts_delayed_reply reply;

  // -%N0 never waits for a type, so it names from the cache as before
  if (opt->savename_delayed == HTS_SAVENAME_DELAYED_NONE)
    return HTS_FALSE;
  // a first run has no cache, and the toggle would pause its -%N2 prefetch
  if (!cache_readable(cache))
    return HTS_FALSE;
  cached = cache_read_including_broken(opt, cache, af->adr, af->fil,
                                       hts_buf_none(), hts_buf_none());
  if (cached.statuscode == -1)
    return HTS_TRUE;
  reply.statuscode = cached.statuscode;
  strcpybuff(reply.contenttype, cached.contenttype);
  return script_guess_missed(opt, af->fil, &reply);
}

/* Write the js_unresolved line of a guess from FROM that failed with REPLY.
   FILE_LINES counts the events FROM wrote. */
static void script_guess_emit(httrackp *const opt, const lien_url *const from,
                              const lien_adrfil *const guess,
                              const hts_delayed_reply *const reply,
                              unsigned *const file_lines) {
  char BIGSTK file[HTS_URLMAXSIZE * 2];
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  hts_js_unresolved e = {.kind = "guess_failed",
                         .status = reply->statuscode,
                         .type = reply->contenttype};

  hts_link_url_nologin(from->adr, from->fil, HTS_BUF(file));
  hts_link_url_nologin(guess->adr, guess->fil, HTS_BUF(url));
  e.file = file;
  e.text = hts_span_of(url);
  hts_events_js_unresolved(opt, &e, file_lines);
}

/* Should the string guessing GUESS keep its text? AFS and WAITED come from its
   wait. PRIOR_MISS is an earlier miss of the URL, or NULL. A new miss is
   recorded and logged. Every failed guess is reported. FROM is the page or
   script it came from, and FILE_LINES counts its events. */
static hts_boolean script_guess_kept(
    httrackp *const opt, hash_struct *const hash, const lien_url *const from,
    const hts_guess_miss *const prior_miss, const lien_adrfil *const guess,
    const lien_adrfilsave *const afs, const hts_delayed_reply *const waited,
    unsigned *const file_lines) {
  hts_guess_miss BIGSTK miss;
  const hts_guess_miss *onto;

  if (prior_miss != NULL) {
    if (!script_guess_missed(opt, guess->fil, &prior_miss->reply))
      return HTS_FALSE;
    script_guess_emit(opt, from, guess, &prior_miss->reply, file_lines);
    return HTS_TRUE;
  }
  // keep a redirect onto an earlier miss while no link saves its page
  onto = hash_guess_miss(hash, afs->af.adr, afs->af.fil);
  if (onto != NULL && !hts_savename_claimed(opt, afs->save)) {
    script_guess_emit(opt, from, guess, &onto->reply, file_lines);
    return HTS_TRUE;
  }
  miss.reply = *waited;
  if (!script_guess_missed(opt, guess->fil, &miss.reply))
    return HTS_FALSE;
  miss.guess = *guess;
  miss.afs = *afs;
  hash_guess_miss_add(hash, &miss);
  hts_log_print(opt, LOG_WARNING,
                "link guessed from a script in %s%s failed (status %d, type "
                "%s), so its text is kept: %s%s",
                adr_nologin(opt, from->adr), from->fil, miss.reply.statuscode,
                miss.reply.contenttype, adr_nologin(opt, guess->adr),
                guess->fil);
  script_guess_emit(opt, from, guess, &miss.reply, file_lines);
  return HTS_TRUE;
}

/* Is SAVE the mirror folder, one host folder, then FIL, as the default -N0
   layout saves an unrenamed file? */
static hts_boolean saved_at_url_path(httrackp *const opt,
                                     const char *const save,
                                     const char *const fil) {
  const hts_span base = hts_span_of(StringBuff(opt->path_html_utf8));
  const hts_span saved = hts_span_of(save);
  hts_span host, path;

  // under -N0 the prefix always matches, so this only guards the skip
  return opt->savename_type == 0 && hts_span_starts_with(saved, base) &&
         hts_span_split(hts_span_skip(saved, base.len), '/', &host, &path) &&
         hts_span_eq(path, hts_span_skip(hts_span_of(fil), 1));
}

/* Does rel, a relative link to save, also name save from holder's folder? */
static hts_boolean relative_link_reads_from(const char *const rel,
                                            const char *const save,
                                            const char *const holder) {
  const char *const slash = strrchr(holder, '/');
  char BIGSTK full[HTS_URLMAXSIZE * 4];
  char BIGSTK want[HTS_URLMAXSIZE * 2];

  if (!hts_buf_put_span(HTS_BUF(full),
                        hts_span_at(holder, slash != NULL
                                                ? (size_t) (slash - holder) + 1
                                                : 0)) ||
      !hts_buf_try_cat(HTS_BUF(full), rel) ||
      !hts_buf_try_cpy(HTS_BUF(want), save))
    return HTS_FALSE;
  fil_simplifie(full);
  fil_simplifie(want); /* drops a leading "./", as full lost its own */
  return strcmp(full, want) == 0;
}

/* Should a root-relative link in an external .js file stay root-relative? It
   does when the link, the script and the page that loaded it share a host and
   the link is saved at its URL path, so it works from pages at any depth. */
static hts_boolean js_keeps_root_link(const parse_state *const ps,
                                      httrackp *const opt, const int ptr,
                                      const char *const lien,
                                      const lien_adrfilsave *const afs) {
  int page;

  if (!ps->script.inscript_locked || ps->script.css_file ||
      ps->script.inscriptgen || opt->single_file)
    return HTS_FALSE;
  // "//host/x" is protocol-relative, not root-relative
  if (lien[0] != '/' || lien[1] == '/' ||
      strcmp(afs->af.adr, heap_at(opt, ptr)->adr) != 0)
    return HTS_FALSE;
  // a page on another host would read "/x" on its own host; the initiator is
  // the page that loaded the script, through any chain of scripts
  page = heap_at(opt, ptr)->fetch.initiator;
  return page > 0 && page < opt->lien_tot &&
         strcmp(afs->af.adr, heap_adr(opt, page)) == 0 &&
         saved_at_url_path(opt, afs->save, afs->af.fil);
}

/* Drop the tag's integrity= once its link is the mirror's copy, which
   httrack may rewrite. */
static void sri_drop_if_copied(parse_state *const ps) {
  if (!ps->tag.open || ps->tag.sri.len == 0 ||
      !((tag_name_is(ps, "script") && attr_is(ps, "src")) ||
        (tag_name_is(ps, "link") && attr_is(ps, "href"))))
    return;
  ps->tag.sri_drop = HTS_TRUE;
  sink_cut(&ps->sink, ps->tag.sri_at, ps->tag.sri_end - ps->tag.sri_at);
  // the copy sits below plain_from, which page copies leave at the sink end
  assertf(ps->plain_from >= ps->tag.sri_end);
  ps->plain_from -= ps->tag.sri_end - ps->tag.sri_at;
  ps->tag.sri_at = ps->tag.sri_end = 0;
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

  // -K4 keeps every link as written, so it keeps the base they resolve against
  if (link_role_is_base(lk->p_type) &&
      opt->urlmode != HTS_URLMODE_KEEP_ORIGINAL) { // skip it
    /* An emptied base href leaves <base >, which means "no
       base" and stops a framework that requires one (Angular
       throws). An empty href keeps the document itself as the
       base, so every reference resolves as it did. */
    if (lk->p_type == HTS_LINK_BASE)
      sink_add(&ps->sink, lk->p_xmlbase ? "xml:base=\"\"" : "href=\"\"");
    // resume at the attribute's end, not at a '#' inside it
    eadr = lk->value_end + (quote != '\0' ? 1 : 0);
    ps->lastsaved = eadr;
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

          strcpybuff(tempo, afs->af.fil);
          emit_applet_codebase(ps, opt, r, HTS_BUF(tempo),
                               &add_class_dots_to_patch, p_flush, afs->af.adr);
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
    sri_drop_if_copied(ps);
    // last written + 1, before the ++ that follows
    ps->lastsaved = eadr - 1;
  } else if (opt->urlmode == HTS_URLMODE_ABSOLUTE_URI) {
    // a backslash ends a CSS or script link, but \" or \' only closes a string
    const hts_boolean cut_at_escape =
        eadr[-1] == '\\' && eadr[0] != '"' && eadr[0] != '\'';

    sink_add_root_path(&ps->sink, afs->af.fil, cut_at_escape);
    sri_drop_if_copied(ps);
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
    sri_drop_if_copied(ps);
    // last written + 1, before the ++ that follows
    ps->lastsaved = eadr - 1;
  } else if (opt->urlmode == HTS_URLMODE_RELATIVE) {
    char BIGSTK tempo[HTS_URLMAXSIZE * 2];

    const hts_boolean keep_root = js_keeps_root_link(ps, opt, ptr, lien, afs);
    // compute the relative link, or keep a shared script's root link
    const hts_boolean built =
        keep_root ? hts_buf_put_span(HTS_BUF(tempo), hts_span_of(afs->af.fil))
                  : lienrelatif(HTS_BUF(tempo), afs->save,
                                heap_relative_sav(opt, ptr, from_parent)) == 0;

    /* --single-file expands a script from its own folder, so a link written
       for the parent page is marked only when it reads the same from there. */
    const hts_boolean sf_reads_here =
        !opt->single_file || !built || keep_root || !from_parent ||
        relative_link_reads_from(tempo, afs->save, heap_sav(opt, ptr));

    if (built) {
      sri_drop_if_copied(ps);
      if (keep_root)
        hts_engine_of(opt)->needs_server.root_links++;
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
      hts_log_print(opt, LOG_DEBUG, "%s link at %s build with %s and %s: %s",
                    keep_root ? "root" : "relative",
                    adr_nologin(opt, afs->af.adr), afs->save,
                    heap_relative_sav(opt, ptr, from_parent), tempo);

      // an applet code link needs a codebase first
      if (lk->p_type == HTS_LINK_APPLET_CODE) {

        if (p_flush) {
          emit_applet_codebase(ps, opt, r, HTS_BUF(tempo),
                               &add_class_dots_to_patch, p_flush, NULL);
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
            (opt->single_file && sf_reads_here && ps->doc.sf_may_mark &&
             !ps->page.in_media && lk->p_type == HTS_LINK_PLAIN &&
             !lk->p_searchMETAURL && (sf_tag != NULL || sf_tagless_body))
                ? singlefile_ref_class(sf_tag, tag_attr_start, r->adr)
                : 0;
        const size_t sf_start = TypedArraySize(ps->sink.buf);

        // a bare name would be a module id, which the browser refuses
        // (not in an attribute, whose entities can hide a <!-- comment)
        if (lk->module_specifier && ps->script.js_literals &&
            !ps->script.incss && !ps->script.inscript_tag &&
            !js_specifier_is_url(tempo))
          sink_add(&ps->sink, "./");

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

/* Is link i parsed after the link at ptr? With -p7, a file that is not html
   waits for the second pass. */
static hts_boolean link_parsed_later(httrackp *opt, int i, int ptr,
                                     int numero_passe) {
  const int pass2 = heap_at(opt, i)->pass2;

  if (pass2 < 0) // cancelled or done
    return HTS_FALSE;
  if ((opt->getmode & HTS_GETMODE_HTML_FIRST) != 0 && numero_passe == 0 &&
      pass2 > 0)
    return HTS_TRUE;
  return i > ptr;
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
          /* A script's links resolve against its parent page, so a page of
             its own host takes over from another host's while it waits. */
          if (!just_test_it && link_parsed_later(opt, i, ptr, numero_passe) &&
              heap_at(opt, i)->precedent > 0 &&
              ishtml(opt, heap_at(opt, i)->fil) == 0 &&
              hts_adr_same_host(heap_at(opt, i)->adr, heap_adr(opt, ptr)) &&
              !hts_adr_same_host(heap_at(opt, i)->adr,
                                 heap_parent_adr(opt, i))) {
            heap_at(opt, i)->precedent = ptr;
            heap_at(opt, i)->fetch = *link_fetch; // as when first recorded
          }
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
              /* page 0 lists the start URLs, and former is one as typed
                 when it moved; a link by path inherits its page's login */
              const lien_adrfil *const typed = ptr != 0 ? NULL
                                               : former->adr[0] != '\0'
                                                   ? former
                                                   : &afs->af;

              if (ishtml(opt, afs->af.fil) != 0 && // not for a lone file
                  !hts_record_robots_txt(opt, afs->af.adr, afs->af.fil, ptr,
                                         numero_passe,
                                         typed != NULL ? typed->adr : NULL,
                                         typed != NULL ? typed->fil : NULL))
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

/* The page capture_link() works on, built once by htsparse(). */
typedef struct capture_page {
  httrackp *opt;
  htsmoduleStruct *str;
  htsmoduleStructExtended *stre;
  htsblk *r;
  struct_back *sback;
  cache_back *cache;
  hash_struct *hash;
  int numero_passe;
  int ptr;              /* the page's index in the heap */
  const char *codebase; /* the applet codebase, or "" */
  hts_buf catbuff;
  const script_automate *saut;
} capture_page;

/* How script_guess_wait_reply() ended. */
typedef enum script_guess_wait {
  SCRIPT_GUESS_WAIT_DONE,      /* REPLY holds the headers, if any arrived */
  SCRIPT_GUESS_WAIT_CANCELLED, /* a skip, a stop or a filter: leave it online */
  SCRIPT_GUESS_WAIT_ABORTED    /* the loop callback asked to abort */
} script_guess_wait;

/* Fetch AFS under its current name until its headers arrive, and fill REPLY
   from them. REPLY is left untouched when no headers arrived. */
static script_guess_wait script_guess_wait_reply(
    const capture_page *const pg, const lien_adrfilsave *const afs,
    hts_fetch_meta *const fetch, hts_delayed_reply *const reply) {
  httrackp *const opt = pg->opt;
  const int ptr = pg->ptr;
  lien_back *const back = pg->sback->lnk;

  for (;;) {
    int b;

    hts_control_queued(opt, afs->af.adr, afs->af.fil);
    if (!hts_wait_available_socket(pg->sback, opt, pg->cache, ptr))
      return SCRIPT_GUESS_WAIT_ABORTED;
    if (hts_is_exiting(opt))
      return SCRIPT_GUESS_WAIT_CANCELLED;
    // a pause can hold the guess while setfilters refuses it
    const char *const rule =
        hts_control_refusing_rule(opt, afs->af.adr, afs->af.fil);
    if (rule != NULL) {
      hts_link_refused(opt, ptr, afs->af.adr, afs->af.fil, HTS_REFUSAL_FILTER,
                       rule);
      return SCRIPT_GUESS_WAIT_CANCELLED;
    }
    if (back_add_if_not_exists(pg->sback, opt, pg->cache, afs->af.adr,
                               afs->af.fil, afs->save, heap_adr(opt, ptr),
                               heap_fil(opt, ptr), 0, fetch) == -1 ||
        (b = back_index(opt, pg->sback, afs->af.adr, afs->af.fil, afs->save)) <
            0)
      return SCRIPT_GUESS_WAIT_DONE;
    back[b].early_add = 1; // the later fetch of this link reuses the slot
    back_set_locked(pg->sback, b);
    while (back_awaits_headers(&back[b])) {
      back_wait(pg->sback, opt, pg->cache, 0);
      back_fillmax(pg->sback, opt, pg->cache, ptr, pg->numero_passe);
      if (!hts_loop_tick(pg->sback, opt, b, ptr)) {
        hts_note_stop(&opt->state.exit_xh);
        back_set_unlocked(pg->sback, b);
        return SCRIPT_GUESS_WAIT_ABORTED;
      }
      (void) !hts_poll_abort_request(opt); /* hts_is_exiting() acts on it */
      const hts_boolean skipped = hts_take_skip(opt);

      if (skipped || !back_checkmirror(opt) || hts_is_exiting(opt)) {
        if (!skipped)
          back_finish_stopped(opt, pg->cache, pg->sback, b);
        back_delete(opt, pg->cache, pg->sback, b);
        return SCRIPT_GUESS_WAIT_CANCELLED;
      }
    }
    back_set_unlocked(pg->sback, b);
    // an FTP worker owns its slot, so read no reply field from it
    if (back_in_flight(&back[b]) && !back_is_live(back_status(&back[b])))
      return SCRIPT_GUESS_WAIT_DONE;
    // a paused challenge names nothing, so ask again once resumed
    if (back[b].r.statuscode == STATUSCODE_CHALLENGE) {
      back_maydelete(opt, pg->cache, pg->sback, b);
      continue;
    }
    reply->statuscode = back[b].r.statuscode;
    strcpybuff(reply->contenttype, back[b].r.contenttype);
    return SCRIPT_GUESS_WAIT_DONE;
  }
}

/* The link value capture_link() cuts, and where it reports back. */
typedef struct capture_link_ctx {
  hts_boolean from_parent; /* resolve against the parent page, not the script */
  char quote;              /* the quote that ends the value, or '\0' */
  int quoteinscript;       /* the closing quote is escaped, as in \" */
  int noquote;             /* any quote ends the value */
  const char *tag_attr_start;   /* the cursor where the link was found */
  const char *sf_tag;           /* the tag a --single-file link sits in */
  int sf_tagless_body;          /* the link sits in a tagless script body */
  hts_fetch_meta *link_fetch;   /* out: how the link is fetched */
  int *add_class_dots_to_patch; /* out: the dots in code="x.y.z" */
  const char **p_flush;         /* out: flush up to here afterwards */
} capture_link_ctx;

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

/* Is the page an XML document, whose script and style text is markup? */
static hts_boolean doc_is_xml(httrackp *const opt, const htsblk *const r,
                              const char *const file) {
  return compare_mime(opt, r->contenttype, file, "application/xhtml+xml") ||
         compare_mime(opt, r->contenttype, file, "image/svg+xml") ||
         compare_mime(opt, r->contenttype, file, "image/svg-xml");
}

/* Is "at" inside a CDATA section of the XML body? Each call scans on from
   the last one, so the links of a body cost one pass. */
static hts_boolean body_in_cdata(parse_script *const s, const char *const at) {
  const char *p = s->cdata_seen;

  for (; p < at; p++) {
    if (!s->in_cdata && *p == '<' && strncmp(p, "<![CDATA[", 9) == 0) {
      s->in_cdata = HTS_TRUE;
      p += 8;
    } else if (s->in_cdata && *p == ']' && strncmp(p, "]]>", 3) == 0) {
      s->in_cdata = HTS_FALSE;
      p += 2;
    }
  }
  s->cdata_seen = p;
  return s->in_cdata;
}

/* Is the quote at "p" one of the markup, rather than an unescaped "stop",
   which would end the string holding it? */
static hts_boolean attr_quote_at(const char *const p, const char *const floor,
                                 const char stop) {
  return *p != stop || (p > floor && p[-1] == '\\');
}

/* Is the value whose quote is at "open" an attribute of a tag, as in
   <img alt="a>b" src=\"a.gif\">? The walk back to the tag's '<' reads no
   byte before "start", and fails at a '>' or at an unescaped "stop", the
   quote of the string holding the markup. */
static hts_boolean markup_attr_value(const char *const open,
                                     const char *const start, const char stop) {
  const char *const floor = open - start > 2048 ? open - 2048 : start;
  const char *p = open;
  const char *name_end;

  if (p > floor && p[-1] == '\\')
    p--;
  while (p > floor && is_realspace(p[-1]))
    p--;
  if (p == floor || *--p != '=')
    return HTS_FALSE;
  while (p > floor && is_realspace(p[-1]))
    p--;
  name_end = p;
  while (p > floor && (hts_isalnum((unsigned char) p[-1]) ||
                       (p[-1] != '\0' && strchr("-_:.", p[-1]) != NULL)))
    p--;
  if (p == name_end || p == floor || !is_realspace(p[-1]))
    return HTS_FALSE;
  while (p > floor) {
    const char c = *--p;

    if (c == '<')
      return hts_isalpha((unsigned char) p[1]);
    if (c == '>')
      return HTS_FALSE;
    if (c == '"' || c == '\'') {
      if (!attr_quote_at(p, floor, stop))
        return HTS_FALSE;
      do { // skip an earlier quoted value
        if (p == floor)
          return HTS_FALSE;
        p--;
      } while (*p != c || !attr_quote_at(p, floor, stop));
    }
  }
  return HTS_FALSE;
}

/* Does a browser decode the references of the script or style link at
   ps->html? OPEN is the quote that opened it, or NULL. It does in an XML
   document out of CDATA, and in the value of a tag that a script string or a
   script of another type holds. An HTML page reads svg and math scripts raw
   too, because their markup can close early. */
static hts_boolean link_in_markup(parse_state *const ps,
                                  const char *const open) {
  parse_script *const s = &ps->script;
  char stop;

  /* a handler value is markup already, and has no script body to scan */
  if (!s->inscript || s->inscript_tag)
    return HTS_FALSE;
  if (ps->doc.xml && !body_in_cdata(s, ps->html))
    return HTS_TRUE;
  if (open == NULL)
    return HTS_FALSE;
  if (s->template_body)
    return markup_attr_value(open, s->body, '\0');
  stop = js_quote_of(s->inscript_state_pos);
  return stop != '\0' && attr_quote_at(open, s->body, stop) &&
         markup_attr_value(open, s->body, stop);
}

/* Cut, resolve, rewrite and record the link at ps->html, given the scan
   state OK. Moves ps->html through SAUT, writes ps->sink, ps->lastsaved
   and ps->page, and updates *LINK_FETCH, *ADD_CLASS_DOTS_TO_PATCH and
   *P_FLUSH. Leaves the tag when the cut reaches its '>', and sets
   *stre->error_ when a callback refuses the link. */
static capture_link_status capture_link(parse_state *const ps,
                                        const parse_link *const lk,
                                        const capture_page *const pg,
                                        const capture_link_ctx *const ln,
                                        int ok) {
  httrackp *const opt = pg->opt;
  htsblk *const r = pg->r; // HT_add_adr reads r
  const int ptr = pg->ptr;
  const char quote = ln->quote;
  const int quoteinscript = ln->quoteinscript;
  const int noquote = ln->noquote;
  /* whitespace ends a value without quotes, and its srcset list with it */
  const hts_boolean unquoted =
      (!noquote || ps->script.inscriptgen) && quote == '\0';
  const char *eadr = NULL; /* end of the URL */
  hts_boolean not_url = HTS_FALSE;
  hts_boolean gen_cut = HTS_FALSE; /* stopped at a write string's end */
  hts_boolean escaped_slash = HTS_FALSE; /* stopped at a script's \/ */
  hts_boolean too_long = HTS_FALSE;
  const char *origin = NULL; /* the address a link resolves against */
  /* script or style text, where a browser decodes no reference */
  const hts_boolean raw_text = sink_raw_text(&ps->sink);

  /* srcset: skip leading commas, and whitespace in a quoted value, before
     each candidate; the skipped bytes flush verbatim below */
  if (lk->srcset_p) {
    while (ps->html < r->adr + r->size &&
           (*ps->html == ',' || (!unquoted && is_realspace(*ps->html))))
      hts_automate_increment(pg->saut, 1);
  }
  eadr = ps->html;

  // ne pas flusher après code si on doit écrire le codebase avant!
  if (lk->p_type != HTS_LINK_APPLET_CODE && !link_role_is_base(lk->p_type)) {
    HT_add_adr;               // refresh
    ps->lastsaved = ps->html; // one past the last byte written
    // après on écrira soit les données initiales,
    // soir une URL/lien modifié!
  } else if (lk->p_type == HTS_LINK_APPLET_CODE)
    *ln->p_flush = ps->html; // flush up to here afterwards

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
        if (lk->value_end != NULL && eadr >= lk->value_end)
          ok = 0; // the reader's value end
        else if (quote == '\n' && *eadr == '\r' && ps->page.in_media != NULL &&
                 strcmp(ps->page.in_media, "LNK") == 0)
          ok = 0;                   // a playlist line may end in CR
        else if (is_space(*eadr)) { // guillemets,CR, etc
          if ((*eadr == quote &&
               (!quoteinscript || *(eadr - 1) == '\\')) // end quote
              ||
              (noquote && (*eadr == '\"' || *eadr == '\'')) // end at any quote
              || (unquoted && is_realspace(*eadr) &&
                  lk->value_end == NULL) // unquoted href
              || lk->srcset_p // whitespace ends a srcset candidate URL
              // the quote after a refresh URL= closes the URL
              || (lk->meta_quote != '\0' && *eadr == lk->meta_quote))
            ok = 0; // no closing quote to wait for, or it is here
        } else if (lk->ending_p && (*eadr == lk->ending_p))
          ok = 0;
        else if (lk->entity_end != '\0' && *eadr == '&' &&
                 html_entity_quote(eadr, NULL) == lk->entity_end)
          ok = 0;
        else {
          switch (*eadr) {
          case '>':
            if (!quote)
              ok = 0;
            break;
            /*case '<': */
          case '#':
            /* a playlist link can start the buffer (#EXTM3U); "&#40;" is a
               reference in markup, but raw text has none */
            if (eadr == r->adr || *(eadr - 1) != '&' || raw_text)
              ok = 0;
            break;
          case '&':
            /* a browser decodes "&#35;" before it splits off the fragment */
            if (!raw_text && html_ref_is_hash(eadr))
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
      // a string that runs past the value is no link: leave it as is
      if (ok == 1 && lk->scan_end != NULL && eadr >= lk->scan_end)
        ok = -1;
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
      if (*ps->html != '#' && (raw_text || !html_ref_is_hash(ps->html)) &&
          quote && !gen_cut && !escaped_slash &&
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

    // in a value, the rewrite would lose the backslash escaping the quote
    if (ok == 0 && lk->scan_end != NULL &&
        (eadr[-1] == '"' || eadr[-1] == '\'' ||
         eadr[-1] == '&') && // a quote ends it, raw or as an entity
        value_ends_escaped(value))
      ok = -1;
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
        *pg->stre->error_ = 1;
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
          link_reject(opt, pg->stre, "multiple-archive", lien);
        }
      }

      if (!decode_link_escapes(pg->str, pg->stre, HTS_BUF(lien), pg->catbuff,
                               raw_text))
        report_too_long(opt, ps, lk, ptr, written);

      hts_link_backslash_to_slash(lien);

      // drop each redundant "./"
      while (link_dot_slash_is_redundant(lien, lk->p_type)) {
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
        // skip a kept "./", because only the class name has dots
        char *const name = lien + (lien[0] == '.' && lien[1] == '/' ? 2 : 0);
        char *const last = strrchr(name, '.');
        char *b;

        *ln->add_class_dots_to_patch = 0;
        // only a dot between two names is a package dot: others could make
        // "//host"
        for (b = name; last != NULL && b < last; b++) {
          if (*b == '.' && b != name && strchr("/:.", b[-1]) == NULL &&
              strchr("/:.", b[1]) == NULL) {
            (*ln->add_class_dots_to_patch)++;
            *b = '/';
          }
        }
      }
      origin = heap_relative_adr(opt, ptr, ln->from_parent);
      if (strncmp(lien, "//", 2) == 0)
        origin = link_scheme_origin(pg->stre, lk->p_type, origin);
      // drop the scheme's default port from the authority
      hts_strip_default_port(HTS_BUF(lien), origin);
      // vérifier que l'on ne doit pas ajouter de .class
      if (!*pg->stre->error_) {
        if (lk->add_class) {
          const char *const a = hts_path_ext_dot(lien, "/");

          if (a == NULL || !hts_streq_ci(a, ".class"))
            strcatbuff(lien, ".class");
        }
      }
      if (!*pg->stre->error_ &&
          !resolve_link_base(pg->str, pg->stre, HTS_BUF(lien), lk))
        report_too_long(opt, ps, lk, ptr, written);
      // transformer lien quelconque (http, relatif, etc) en une adresse
      // et un chemin+fichier (adr,fil)
      if (!*pg->stre->error_) {
        int reponse;

        hts_log_print(
            opt, LOG_DEBUG, "build relative link %s with %s%s",
            url_nologin(opt, lien),
            adr_nologin(opt, heap_relative_adr(opt, ptr, ln->from_parent)),
            heap_relative_fil(opt, ptr, ln->from_parent));
        // the start page (ptr 0) holds the typed URLs, which may be local
        if ((reponse = (ptr == 0 ? ident_url_relatif_start : ident_url_relatif)(
                 lien, origin, heap_relative_fil(opt, ptr, ln->from_parent),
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
                adr_nologin(opt, heap_relative_adr(opt, ptr, ln->from_parent)),
                heap_relative_fil(opt, ptr, ln->from_parent));
          }
        } else {
          hts_log_print(
              opt, LOG_DEBUG, "built relative link %s with %s%s -> %s%s",
              url_nologin(opt, lien),
              adr_nologin(opt, heap_relative_adr(opt, ptr, ln->from_parent)),
              heap_relative_fil(opt, ptr, ln->from_parent),
              adr_nologin(opt, afs.af.adr), afs.af.fil);
          // a start URL: the user typed its login, so keep it for its folder
          if (ptr == 0)
            hts_keep_typed_login(opt, afs.af.adr, afs.af.fil);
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
                ps->tag.intag_name ? ln->tag_attr_start : NULL,
                ps->script.css_file, &set_prio_to, &just_test_it);
            hts_log_print(opt, LOG_DEBUG, "result for wizard link test: %d",
                          forbidden_url);
            if (forbidden_url != 1 && !just_test_it &&
                hts_robots_refuse_unread(opt, pg->sback, pg->cache, ptr,
                                         pg->numero_passe, afs.af.adr,
                                         afs.af.fil))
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
        hts_delayed_reply reply;
        // a guess of a link the run does not hold yet, and may fetch
        const hts_boolean new_guess =
            lk->script_guess && forbidden_url != 1 &&
            hash_read(pg->hash, afs.af.adr, afs.af.fil, HASH_STRUCT_ADR_PATH) <
                0;
        // a guess of this URL failed earlier in the run
        const hts_guess_miss *const prior_miss =
            new_guess ? hash_guess_miss(pg->hash, afs.af.adr, afs.af.fil)
                      : NULL;
        lien_adrfil guess; // the URL as guessed, before any redirect
        const hts_boolean delayed_cached = opt->delayed_cached;
        // write the string back unchanged, because its guess failed
        hts_boolean keep_text = HTS_FALSE;

        // En cas de moved, adresse première
        lien_adrfil former;

        reply.statuscode = 0;
        reply.contenttype[0] = '\0';
        if (new_guess) {
          strcpybuff(guess.adr, afs.af.adr);
          strcpybuff(guess.fil, afs.af.fil);
        }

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
        // an update asks the server again, as -%D0 does,
        // unless the cache holds a hit
        if (new_guess && prior_miss == NULL &&
            script_guess_asked_again(opt, pg->cache, &afs.af))
          opt->delayed_cached = HTS_FALSE;
        if (!link_role_is_base(lk->p_type)) {
          if (forbidden_url != 1) {
            char BIGSTK last_adr[HTS_URLMAXSIZE * 2];

            /* Calc */
            last_adr[0] = '\0';
            strcpybuff(last_adr, afs.af.adr); // ancienne adresse
            r_sv =
                url_savename(&afs, &former, heap_at(opt, ptr)->adr,
                             heap_at(opt, ptr)->fil, opt, pg->sback, pg->cache,
                             pg->hash, ptr, pg->numero_passe, NULL);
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
                    ps->tag.intag_name ? ln->tag_attr_start : NULL,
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
        if (ps->doc.link_frame < 0)
          ps->doc.link_frame =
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
              .tagless_body = ln->sf_tagless_body};

          parse_fetch_meta(opt, ptr, ln->link_fetch, &flags, ps->doc.link_frame,
                           &ps->doc.fetch_tag, ln->sf_tag, ln->tag_attr_start,
                           afs.af.fil);
        }
        /* Naming followed redirects whose hops it does not keep. */
        if (former.adr[0] != '\0')
          ln->link_fetch->dest = HTS_FETCH_DEST_UNKNOWN;
        // resolve unresolved type
        const hts_boolean waits =
            r_sv != -1 && !link_role_is_base(lk->p_type) &&
            forbidden_url == 0 && IS_DELAYED_EXT(afs.save);
        // -u1 (the default) names a slash URL index.html untested, so wait
        // under that name unless a page already holds it
        const hts_boolean slash_guess_waits =
            new_guess && r_sv != -1 && forbidden_url == 0 && !just_test_it &&
            opt->check_type == 1 &&
            opt->savename_delayed != HTS_SAVENAME_DELAYED_NONE &&
            hts_lastchar(afs.af.fil) == '/' &&
            hash_read(pg->hash, afs.save, NULL, HASH_STRUCT_FILENAME) < 0;
        if (waits)
          r_sv = hts_wait_delayed(pg->str, &afs, heap_at(opt, ptr)->adr,
                                  heap_at(opt, ptr)->fil, &former,
                                  &forbidden_url, ln->link_fetch, &reply);
        else if (slash_guess_waits) {
          switch (script_guess_wait_reply(pg, &afs, ln->link_fetch, &reply)) {
          case SCRIPT_GUESS_WAIT_DONE:
            break;
          case SCRIPT_GUESS_WAIT_CANCELLED:
            forbidden_url = 1;
            break;
          case SCRIPT_GUESS_WAIT_ABORTED:
            r_sv = -1;
            break;
          }
        }
        opt->delayed_cached = delayed_cached;
        if (waits) {
          time_t t;

          /* User interaction, because hts_wait_delayed can be slow.. (3.43) */
          t = time(NULL);
          if (ps->page.user_interact_timestamp == 0 ||
              t - ps->page.user_interact_timestamp > 0) {
            ps->page.user_interact_timestamp = t;
            hts_mirror_process_user_interaction(pg->str, pg->stre);
          }
        }
        if (new_guess && r_sv != -1 && forbidden_url != 1)
          keep_text =
              script_guess_kept(opt, pg->hash, heap_at(opt, ptr), prior_miss,
                                &guess, &afs, &reply, &ps->page.js_lines);
        // record!
        if (r_sv != -1 && !keep_text) {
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
              ps, lk, opt, r, ptr, ln->from_parent, &afs, forbidden_url, lien,
              eadr, ln->add_class_dots_to_patch, quote, noquote, *ln->p_flush,
              ln->sf_tag, ln->sf_tagless_body, ln->tag_attr_start);

          /* a probe, too, waits for its host's robots.txt */
          if (just_test_it && hts_robots_unread_forbids(
                                  opt, pg->sback, pg->cache, ptr,
                                  pg->numero_passe, afs.af.adr, afs.af.fil))
            just_test_it = 0;
          if (!capture_record(ps, opt, pg->stre, pg->hash, pg->numero_passe,
                              ptr, pg->codebase, lk, &afs, &former,
                              ln->link_fetch, forbidden_url, just_test_it,
                              set_prio_to, meme_adresse)) {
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
    hts_automate_increment(pg->saut, (int) (eadr - 1 - ps->html));
  }

  /* srcset candidate loop: skip the descriptor and comma, then
     have the caller re-enter the capture for the next URL. */
  if (lk->srcset_p && ok == 0) {
    const char *next = NULL;

    hts_srcset_skip(hts_span_between(ps->html, r->adr + r->size), quote,
                    unquoted, &next);
    if (next != NULL) {
      hts_automate_increment(
          pg->saut, (int) (next - ps->html)); // keep the automate in sync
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

    /* the parser reads C strings, and a preprocess hook may add NULs */
    if (r->adr != NULL) {
      hts_blk_replace_nuls(
          r, is_link_list_mime(opt, r->contenttype, heap_fil(opt, ptr)));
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
                     .cdata_seen = r->adr,
                     .js_literals = HTS_TRUE},
          .doc = {.link_frame = -1,
                  .sf_may_mark = sf_may_mark,
                  .xml = ptr > 0 && doc_is_xml(opt, r, str->url_file)},
          .page = {.back_add_stats = opt->state.back_add_stats}};
      parse_state *const ps = &ps_store;

      ps->sink.enabled = (opt->getmode & HTS_GETMODE_HTML) && ptr > 0;
      ps->sink.limit = hts_parse_sink_limit(r->size);
      ps->sink.inscript = &ps->script.inscript;
      ps->sink.inscript_tag = &ps->script.inscript_tag;
      ps->sink.inscriptgen = &ps->script.inscriptgen;
      ps->sink.link_decodes = &ps->script.link_decodes;
      ps->lastsaved = ps->html;

      const script_automate saut = {&ps->script, &ps->html,
                                    &hts_engine_of(opt)->needs_server};
      const capture_page page = {.opt = opt,
                                 .str = str,
                                 .stre = stre,
                                 .r = r,
                                 .sback = sback,
                                 .cache = cache,
                                 .hash = hash,
                                 .numero_passe = numero_passe,
                                 .ptr = ptr,
                                 .codebase = codebase,
                                 .catbuff = HTS_BUF(catbuff),
                                 .saut = &saut};

      /* Primary list or URLs */
      if (ptr == 0) {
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
        ps->script.inscript = 0;
        ps->script.inscript_name = "media";
        ps->tag.intag_start_valid = 0;
        ps->page.in_media = "LNK"; // real media! -> links
      }
      /* Or a m3u playlist */
      else if (is_playlist_mime(opt, r->contenttype, str->url_file) != 0) {
        ps->script.inscript = 0;
        ps->script.inscript_name = "media";
        ps->tag.intag_start_valid = 0;
        ps->page.in_media = "LNK"; // m3u! -> links
      } else if (compare_mime(opt, r->contenttype, str->url_file,
                              "application/x-authorware-map") !=
                 0) { /* macromedia aam file */
        ps->script.inscript = 0;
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
      opt->state._hts_cancel = 0; // a Skip before this parse was for other work
      opt->state._hts_in_html_parsing = 1;      // flag pour indiquer un parsing
      hts_engine_of(opt)->in_htsparse = HTS_TRUE;

      const int parent_relative = ps->page.parent_relative;

      base[0] = '\0'; // clear base href
      ps->tag.page = hts_tag_page_of(hts_span_at(r->adr, (size_t) r->size));
      ps->page.headless_meta_at = headless_meta_at(r);
      // at a srcdoc's end, the loop goes on in the document around it
      while (ps->html - r->adr < r->size ||
             srcdoc_leave(ps, r, hts_buf_at(base, HTS_URLMAXSIZE * 2))) {
        parse_link lk;
        hts_boolean step = HTS_TRUE; // parse_advance steps one byte
        lk.p = 0;
        lk.valid_p = 0;
        lk.module_base = 0;
        lk.module_specifier = 0;
        lk.script_guess = HTS_FALSE;
        lk.ending_p = '\0';
        lk.value_end = NULL;
        lk.scan_end = NULL;
        lk.meta_quote = '\0';
        lk.escape_parens = HTS_FALSE;
        lk.entity_end = '\0';
        lk.archivetag_p = 0;
        lk.srcset_p = 0;
        lk.dataattr_p = 0;
        lk.unquoted_script = 0;
        lk.p_type = HTS_LINK_PLAIN;
        lk.p_xmlbase = HTS_FALSE;
        lk.base_unused = HTS_FALSE;
        lk.base_in_srcdoc = HTS_FALSE;
        lk.p_nocatch = 0;
        lk.p_searchMETAURL = 0;
        lk.add_class = 0;
        int add_class_dots_to_patch = 0; // the '.' in code="x.y.z<realname>"
        const char *p_flush = NULL;
        INSCRIPT inscript_state_pos_prev = ps->script.inscript_state_pos;

        *stre->error_ = 0;
        // I1: a comment byte is in no tag, script or media
        assertf(!ps->script.incomment ||
                (!ps->tag.open && !ps->script.inscript &&
                 !ps->script.inscript_tag && !ps->page.in_media));

        // inline pre-test: the out-of-line helper would run on every byte
        if (!*stre->makeindex_done_ && !ps->page.detect_title &&
            !in_srcdoc(ps) &&
            (opt->makeindex || heap_at(opt, ptr)->depth < opt->depth))
          makeindex_add_page(str, stre, ps->html, ps->served,
                             &ps->page.detect_title, ps->page.in_media);

        /* leave a handler or javascript: URL at its value's end, as in
           <a href="javascript:()" action="foo"> */
        if (ps->script.inscript_tag && handler_ends_here(ps)) {
          ps->script.inscript_tag = ps->script.inscript = 0;
          ps->script.inscriptgen = 0;
          script_state_reset(ps, ps->html);
          if (opt->parsedebug) {
            sink_add(&ps->sink, "<@@ /inscript @@>");
          }
        }

        /* Parse */
        if (ps->page.in_media || ptr == 0 || ps->script.inscript) {
          if (hts_isalpha((unsigned char) *ps->html) || *ps->html == '/' ||
              ps->script.inscript || ps->page.in_media) {
            hts_automate_lookup(&saut);
            if (ps->page.in_media) {
              detect_media(ps, &lk, opt, r);
            } else if (ptr > 0) {
              detect_js_write(ps, opt, r);
              // HTML a script writes, as in document.write("...")
              if (ps->script.inscriptgen)
                detect_written_attr(ps, &lk);
              else
                detect_script(ps, &lk, opt, r);
            } else {          // ptr == 0: one start URL per line
              lk.valid_p = 1; // Valid even if p==0
              while ((ps->html[lk.p] == '\r') || (ps->html[lk.p] == '\n'))
                lk.p++;
              lk.ending_p = '\r';
            }
          }
        } else if (ps->script.incomment) {
          if (*ps->html == '>')
            comment_close(ps, r);
        } else if (ps->tag.open) {
          step = tag_step(ps, &lk, opt, r, base);
        } else if (*ps->html == '<') {
          hts_tag tag;

          // a '<' the reader calls text, as in "< a" or "<3", stays text
          if (hts_tag_read(&ps->tag.page, ps->html, &tag)) {
            if (overruns_rcdata(ps, &tag)) // text up to the element's end
              ps->html = ps->doc.rcdata_close - 1;
            else if (tag.kind == HTS_TAG_DECL) // "<!x", "<?x": nothing read
              ps->html = tag.all.p + tag.all.len - 1;
            else
              tag_enter(ps, opt, r, ptr, codebase, &tag);
          }
        }

        // -%P reads script bytes and the values it scans
        if (opt->parseall && (opt->parsejava & HTSPARSE_NO_AGGRESSIVE) == 0 &&
            ptr > 0 && !ps->page.in_media &&
            (ps->script.inscript || ps->tag.dirty_end != NULL) &&
            !is_realspace(*ps->html))
          parse_dirty_scan(ps, &lk, opt, r, inscript_state_pos_prev);

        // a link a handler or a -%P scanned value holds stays inside it
        lk.scan_end = ps->script.inscript_tag ? ps->script.handler_value_end
                                              : ps->tag.dirty_end;
        if (lk.scan_end != NULL && lk.p >= lk.scan_end - ps->html) {
          lk.p = 0;
          lk.valid_p = 0;
        }
        if (opt->events && ptr > 0 && ps->script.inscript &&
            inscript_state_pos_prev == INSCRIPT_START && lk.p == 0 &&
            !lk.valid_p)
          js_note_unresolved(ps, opt, r, ptr, base);

        if ((lk.p > 0) || (lk.valid_p)) { // on a repéré un lien
          // a module specifier takes the script's own base even in a .js
          const hts_boolean from_parent = parent_relative && !lk.module_base;

          int ok = 1;
          char quote = '\0';
          int quoteinscript = 0;
          int noquote = 0;
          const char *tag_attr_start = ps->html;
          // the tag a --single-file link sits in
          const char *const sf_tag =
              ps->tag.intag_start_valid ? ps->tag.intag_name : NULL;
          const int sf_tagless_body = ps->script.inscript_locked;
          hts_fetch_meta link_fetch = {0};
          const char *open_quote = NULL; // the quote a script value opens

          /* Past the cap nothing fetches links, so write them external. */
          if (hts_maxlinks_no_room(opt)) {
            lk.p_nocatch = 1;
            maxlinks_give_up(opt, stre->exit_xh_);
          }
          // si nofollow ou un stop a été déclenché, réécrire tous les liens en
          // externe
          /* an update keeps following, so the cache keeps its data */
          if ((ps->page.nofollow) ||
              (hts_load_acquire_int(&opt->state.stop) && !opt->is_update))
            lk.p_nocatch = 1;

          // écrire codebase avant, flusher avant code
          if (lk.p_type == HTS_LINK_APPLET_CODE ||
              lk.p_type == HTS_LINK_CODEBASE) {
            HT_add_adr;               // refresh
            ps->lastsaved = ps->html; // one past the last byte written
          }
          hts_automate_increment(&saut, lk.p);
          if (lk.value_end != NULL) { // a tag value: the reader knows its quote
            quote = attr_quote(&ps->tag.attr);
          } else {
            // skip the blanks and the quote before a value found by its word
            while ((is_space(*ps->html) ||
                    (ps->script.inscriptgen && ps->html[0] == '\\' &&
                     is_space(ps->html[1]))) &&
                   quote == '\0' &&
                   (lk.scan_end == NULL || ps->html < lk.scan_end)) {
              if (!quote)
                if ((*ps->html == '\"') || (*ps->html == '\'')) {
                  quote = *ps->html; // the closing quote to wait for
                  open_quote = ps->html;
                  if (ps->script.inscriptgen && *(ps->html - 1) == '\\') {
                    quoteinscript = 1; /* will wait for \" */
                  }
                }
              // puis quitter
              // html++;    // sauter les espaces, "" et cie
              hts_automate_increment(&saut, 1);
            }
          }

          /* Stop at \n (LF) if primary links or link lists */
          if (ptr == 0 ||
              (ps->page.in_media && strcmp(ps->page.in_media, "LNK") == 0))
            quote = '\n';
          /* s'arrêter que ce soit un ' ou un " : pour document.write('<img
           * src="foo'+a); par exemple! */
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
            const char *const end = hts_span_end(ps->tag.attr.value);
            int l = 0;

            // URL= must be in the content= value, not in a later tag
            while ((ps->html + l + 4 <= end) &&
                   !hts_starts_with_ci(ps->html + l, "URL=") && (l < 128))
              l++;
            if (ps->html + l + 4 > end ||
                !hts_starts_with_ci(ps->html + l, "URL="))
              ok = -1;
            else {
              ps->html += l + 4;
              // skip the quote of URL='a.html'
              if ((*ps->html == '\'' || *ps->html == '"') && *ps->html != quote)
                lk.meta_quote = *ps->html++;
            }
          }

          /* parse javascript:document.location=.. as code, not as a link */
          if (ok != -1) {
            // not inside a script, where document.write may hold it
            if (hts_starts_with_ci(ps->html, "javascript:") &&
                !ps->script.inscript) {
              ok = -1;
            }
            if (ok == -1 && ps->tag.open && !ps->script.inscript) {
              /* now inside JavaScript code */
              ps->script.inscript_name = "";
              /* A javascript: URL is JavaScript, whatever an earlier
                 <style> left in incss. */
              ps->script.incss = 0;
              ps->script.inscript_tag = ps->script.inscript = 1;
              script_state_reset(ps, ps->html);
              ps->script.handler_value_end = hts_span_end(ps->tag.attr.value);
              ps->script.brackets.entities = HTS_TRUE;
              if (opt->parsedebug) {
                sink_add(&ps->sink, "<@@ inscript @@>");
              }
            }
          }

          ps->script.link_decodes = link_in_markup(ps, open_quote);
        srcset_next:
          switch (capture_link(
              ps, &lk, &page,
              &(const capture_link_ctx) {.from_parent = from_parent,
                                         .quote = quote,
                                         .quoteinscript = quoteinscript,
                                         .noquote = noquote,
                                         .tag_attr_start = tag_attr_start,
                                         .sf_tag = sf_tag,
                                         .sf_tagless_body = sf_tagless_body,
                                         .link_fetch = &link_fetch,
                                         .add_class_dots_to_patch =
                                             &add_class_dots_to_patch,
                                         .p_flush = &p_flush},
              ok)) {
          case CAPTURE_LINK_NEXT:
            ok = 1;
            goto srcset_next;
          case CAPTURE_LINK_FAIL:
            parse_state_release(ps, r);
            hts_engine_of(opt)->in_htsparse = HTS_FALSE;
            return -1;
          case CAPTURE_LINK_DONE:
            break;
          }
          ps->script.link_decodes = HTS_FALSE;

        } // if (p)

        if (step)
          parse_advance(ps, r, ptr);
        parse_flush(ps, r);
        if (!parse_poll(ps, opt, sback, cache, stre, r, ptr, numero_passe)) {
          parse_state_release(ps, r);
          hts_engine_of(opt)->in_htsparse = HTS_FALSE;
          return -1; // user exit
        }
      }
      iso2022jp_show_text(r, &ps->served);

      // </html> but no <head>, <body> or <meta>: one footer at the very end
      if (ps->page.emited_footer == 0 && ps->page.bare_html_end &&
          !ps->tag.open && !ps->script.inscript &&
          (opt->getmode & HTS_GETMODE_HTML) &&
          is_html_mime_type(r->contenttype)) {
        ps->page.emited_footer = 2; // no charset meta this late
        parse_emit_footer(ps, opt, r, ptr);
      }

      opt->state._hts_in_html_parsing = 0;      // flag
      hts_engine_of(opt)->in_htsparse = HTS_FALSE;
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
      parse_state_release(ps, r);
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
