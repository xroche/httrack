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
/* File: htscontrol.c subroutines:                              */
/*       the --control command channel                          */
/* ------------------------------------------------------------ */

#include "htscontrol.h"

#include "htsarrays.h"
#include "htscharset.h"
#include "coucal/coucal.h"
#include "htscore.h"
#include "htsctype.h"
#include "htsencoding.h"
#include "htsevents.h"
#include "htslib.h"
#include "htsmono.h"
#include "htsrandom.h"
#include "htsrobots.h"
#include "htssandbox.h"

#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* The crawl thread reads the file at most this often. */
#define CONTROL_TICK_MS 100

/* A JSON string value is at most this many bytes, once decoded. */
#define CONTROL_STRING_MAX 4096

/* An id, a cmd or the subject of an error message is at most this many
   bytes. */
#define CONTROL_NAME_MAX 64

/* A request object holds at most this many fields. */
#define JSON_MEMBERS_MAX 16

/* An array holds at most this many strings. */
#define JSON_ARRAY_MAX 1000

/* add_url takes at most this many URLs, and setfilters this many rules. */
#define CONTROL_URLS_MAX 100
#define CONTROL_RULES_MAX 200

/* A step budget or a breakpoint count is at most this, and bytes at most
   CONTROL_BYTES_MAX. */
#define CONTROL_COUNT_MAX 1000000000
#define CONTROL_BYTES_MAX 1000000000000000LL

#define CONTROL_STR_(x) #x
#define CONTROL_STR(x) CONTROL_STR_(x)

static const char *const error_names[HTS_CONTROL_ERROR_COUNT] = {
    "ok",      "bad_json", "too_long", "bad_request", "unknown_cmd",
    "bad_arg", "ending",   "bad_rule", "limit",       "no_memory"};

static const char *const verb_names[HTS_CONTROL_VERB_COUNT + 1] = {
    HTS_SPAN_WORDS("pause", "resume", "stop", "status", "add_url", "setfilters",
                   "step", "breakpoint", "clear_breakpoint")};

static const char *const break_on_names[HTS_BREAK_ON_COUNT + 1] = {
    HTS_SPAN_WORDS("fetched", "queued", "refused")};

/* The fields each verb takes besides v, id and cmd. */
static const char *const verb_fields[HTS_CONTROL_VERB_COUNT] = {
    [HTS_CONTROL_PAUSE] = "",
    [HTS_CONTROL_RESUME] = "",
    [HTS_CONTROL_STOP] = "keep_resume",
    [HTS_CONTROL_STATUS] = "",
    [HTS_CONTROL_ADD_URL] = "urls",
    [HTS_CONTROL_SETFILTERS] = "rules",
    [HTS_CONTROL_STEP] = "files bytes seconds",
    [HTS_CONTROL_BREAKPOINT] = "name on url status mime reason count",
    [HTS_CONTROL_CLEAR_BREAKPOINT] = "name all"};

/* Causes of an engine pause. */
typedef enum control_pause_cause {
  CONTROL_PAUSE_STEP,
  CONTROL_PAUSE_BREAKPOINT,
  CONTROL_PAUSE_CHALLENGE
} control_pause_cause;

static const char *const pause_cause_names[CONTROL_PAUSE_CHALLENGE + 1] = {
    [CONTROL_PAUSE_STEP] = "step",
    [CONTROL_PAUSE_BREAKPOINT] = "breakpoint",
    [CONTROL_PAUSE_CHALLENGE] = "challenge"};

static const char *const add_result_names[HTS_ADD_RESULT_COUNT] = {
    [HTS_ADD_ADDED] = "added",
    [HTS_ADD_EXISTS] = "exists",
    [HTS_ADD_ENVELOPE] = "envelope",
    [HTS_ADD_ROBOTS] = "robots",
    [HTS_ADD_ROBOTS_PENDING] = "robots_pending",
    [HTS_ADD_FILTERED] = "filtered",
    [HTS_ADD_BAD_URL] = "bad_url",
    [HTS_ADD_MAX_LINKS] = "max_links",
    [HTS_ADD_MIME] = "mime",
    [HTS_ADD_NO_MEMORY] = "no_memory",
    [HTS_ADD_NOT_APPLIED] = "not_applied",
    /* written only when the run ends first */
    [HTS_ADD_ROBOTS_QUEUED] = "robots_pending"};

/* ------------------------------------------------------------ */
/* The strict JSON reader                                       */
/* ------------------------------------------------------------ */

typedef enum json_type {
  JSON_STRING,
  JSON_INT,
  JSON_BOOL,
  JSON_ARRAY
} json_type;

/* One field of the request object. */
typedef struct json_member {
  String key;
  json_type type;
  String str;
  LLint num;
  hts_boolean flag;
  char **list; /* the strings of an array, NULL-terminated, or NULL */
  size_t count;
} json_member;

typedef struct json_object {
  json_member m[JSON_MEMBERS_MAX];
  size_t n;
} json_object;

static void json_object_free(json_object *obj) {
  size_t i;

  for (i = 0; i < JSON_MEMBERS_MAX; i++) {
    StringFree(obj->m[i].key);
    StringFree(obj->m[i].str);
    hts_addurl_free(obj->m[i].list);
    obj->m[i].list = NULL;
  }
  obj->n = 0;
}

/* Set why and return HTS_FALSE. */
static hts_boolean json_fail(String *why, const char *msg) {
  StringCopy(*why, msg);
  return HTS_FALSE;
}

static void json_skip_blanks(hts_span *s) {
  while (s->len != 0 && (s->p[0] == ' ' || s->p[0] == '\t' || s->p[0] == '\r' ||
                         s->p[0] == '\n'))
    *s = hts_span_skip(*s, 1);
}

/* Read 4 hex digits at s into *out. */
static hts_boolean json_hex4(hts_span *s, hts_UCS4 *out) {
  hts_UCS4 v = 0;
  size_t i;

  if (s->len < 4)
    return HTS_FALSE;
  for (i = 0; i < 4; i++) {
    const int d = hts_ehexh(s->p[i]);

    if (d < 0)
      return HTS_FALSE;
    v = v * 16 + (hts_UCS4) d;
  }
  *s = hts_span_skip(*s, 4);
  *out = v;
  return HTS_TRUE;
}

/* Read the \u escape after its "\u" into *uc, pairing a surrogate. */
static hts_boolean json_unicode_escape(hts_span *s, hts_UCS4 *uc, String *why) {
  hts_UCS4 lo;

  if (!json_hex4(s, uc))
    return json_fail(why, "bad \\u escape");
  if (*uc >= 0xDC00 && *uc <= 0xDFFF)
    return json_fail(why, "lone surrogate in a \\u escape");
  if (*uc >= 0xD800 && *uc <= 0xDBFF) {
    if (s->len < 2 || s->p[0] != '\\' || s->p[1] != 'u')
      return json_fail(why, "lone surrogate in a \\u escape");
    *s = hts_span_skip(*s, 2);
    if (!json_hex4(s, &lo) || lo < 0xDC00 || lo > 0xDFFF)
      return json_fail(why, "lone surrogate in a \\u escape");
    *uc = 0x10000 + ((*uc - 0xD800) << 10) + (lo - 0xDC00);
  }
  if (*uc == 0)
    return json_fail(why, "NUL in a string");
  return HTS_TRUE;
}

/* Read the string at s, its opening quote included, into out. */
static hts_boolean json_string(hts_span *s, String *out, String *why) {
  StringClear(*out);
  if (hts_span_first(*s) != '"')
    return json_fail(why, "a string was expected");
  *s = hts_span_skip(*s, 1);
  for (;;) {
    const int c = hts_span_first(*s);

    if (c < 0)
      return json_fail(why, "unterminated string");
    if (c == '"') {
      *s = hts_span_skip(*s, 1);
      return HTS_TRUE;
    }
    if (c == 0)
      return json_fail(why, "NUL in a string");
    if (c < 0x20)
      return json_fail(why, "control character in a string");
    if (c == '\\') {
      static const char plain[] = "\"\\/bfnrt";
      static const char meant[] = "\"\\/\b\f\n\r\t";
      const int e = s->len >= 2 ? (unsigned char) s->p[1] : -1;
      const char *const at = e > 0 ? strchr(plain, e) : NULL;

      *s = hts_span_skip(*s, 2);
      if (e == 'u') {
        char utf[8];
        hts_UCS4 uc;
        size_t n;

        if (!json_unicode_escape(s, &uc, why))
          return HTS_FALSE;
        n = hts_writeUTF8(uc, HTS_BUF(utf));
        if (n == 0)
          return json_fail(why, "bad \\u escape");
        StringMemcat(*out, utf, n);
      } else if (at != NULL) {
        StringAddchar(*out, meant[at - plain]);
      } else {
        return json_fail(why, "bad escape in a string");
      }
    } else if (c < 0x80) {
      StringAddchar(*out, (char) c);
      *s = hts_span_skip(*s, 1);
    } else {
      hts_UCS4 uc;
      const size_t n = hts_readUTF8(*s, &uc);

      if (n == 0)
        return json_fail(why, "invalid UTF-8 in a string");
      StringMemcat(*out, s->p, n);
      *s = hts_span_skip(*s, n);
    }
    if (StringLength(*out) > CONTROL_STRING_MAX)
      return json_fail(why,
                       "string over " CONTROL_STR(CONTROL_STRING_MAX) " bytes");
  }
}

/* Read the integer at s into *out. */
static hts_boolean json_int(hts_span *s, LLint *out, String *why) {
  const hts_boolean neg = hts_span_first(*s) == '-';
  LLint v = 0;
  size_t digits = 0;
  int c;

  if (neg)
    *s = hts_span_skip(*s, 1);
  while ((c = hts_span_first(*s)) >= '0' && c <= '9') {
    const int d = c - '0';

    if (digits == 1 && v == 0)
      return json_fail(why, "leading zero in a number");
    if (v > (INT64_MAX - d) / 10)
      return json_fail(why, "number out of range");
    v = v * 10 + d;
    digits++;
    *s = hts_span_skip(*s, 1);
  }
  if (digits == 0)
    return json_fail(why, "bad number");
  if (c == '.' || c == 'e' || c == 'E')
    return json_fail(why, "only integers are allowed");
  *out = neg ? -v : v;
  return HTS_TRUE;
}

/* Add a copy of item to the strings of m. */
static hts_boolean json_array_add(json_member *m, const String *item,
                                  String *why) {
  char **const list =
      m->count < JSON_ARRAY_MAX
          ? (char **) realloct(m->list, (m->count + 2) * sizeof(char *))
          : NULL;

  if (list == NULL)
    return json_fail(why, m->count < JSON_ARRAY_MAX
                              ? "out of memory"
                              : "an array holds at most " CONTROL_STR(
                                    JSON_ARRAY_MAX) " strings");
  m->list = list;
  if ((list[m->count] = strdupt(StringBuff(*item))) == NULL)
    return json_fail(why, "out of memory");
  list[++m->count] = NULL;
  return HTS_TRUE;
}

/* Read the array of strings at s, its '[' included, into m. */
static hts_boolean json_array(hts_span *s, json_member *m, String *why) {
  String item = STRING_EMPTY;
  hts_boolean ok = HTS_TRUE;

  *s = hts_span_skip(*s, 1);
  json_skip_blanks(s);
  if (hts_span_first(*s) == ']') {
    *s = hts_span_skip(*s, 1);
    return HTS_TRUE;
  }
  for (;;) {
    json_skip_blanks(s);
    if (hts_span_first(*s) != '"') {
      ok = json_fail(why, "an array holds only strings");
      break;
    }
    if (!json_string(s, &item, why) || !json_array_add(m, &item, why)) {
      ok = HTS_FALSE;
      break;
    }
    json_skip_blanks(s);
    if (hts_span_first(*s) == ']') {
      *s = hts_span_skip(*s, 1);
      break;
    }
    if (hts_span_first(*s) != ',') {
      ok = json_fail(why, "',' or ']' was expected");
      break;
    }
    *s = hts_span_skip(*s, 1);
  }
  StringFree(item);
  return ok;
}

/* Does the word lit start s? Then skip it. */
static hts_boolean json_word(hts_span *s, const char *lit) {
  if (!hts_span_starts_with(*s, hts_span_of(lit)))
    return HTS_FALSE;
  *s = hts_span_skip(*s, strlen(lit));
  return HTS_TRUE;
}

static hts_boolean json_value(hts_span *s, json_member *m, String *why) {
  const int c = hts_span_first(*s);

  if (c == '"') {
    m->type = JSON_STRING;
    return json_string(s, &m->str, why);
  }
  if (c == '-' || (c >= '0' && c <= '9')) {
    m->type = JSON_INT;
    return json_int(s, &m->num, why);
  }
  if (c == '[') {
    m->type = JSON_ARRAY;
    return json_array(s, m, why);
  }
  m->type = JSON_BOOL;
  if (json_word(s, "true")) {
    m->flag = HTS_TRUE;
    return HTS_TRUE;
  }
  if (json_word(s, "false")) {
    m->flag = HTS_FALSE;
    return HTS_TRUE;
  }
  if (c == '{')
    return json_fail(why, "nested objects are not allowed");
  if (json_word(s, "null"))
    return json_fail(why, "null is not allowed");
  return json_fail(why, "a value was expected");
}

/* The field key of obj, or NULL. */
static json_member *json_find(json_object *obj, const char *key) {
  size_t i;

  for (i = 0; i < obj->n; i++)
    if (strcmp(StringBuff(obj->m[i].key), key) == 0)
      return &obj->m[i];
  return NULL;
}

/* Parse line as one object into obj. On a failure, obj keeps the fields read
   before it. */
static hts_boolean json_object_parse(hts_span s, json_object *obj,
                                     String *why) {
  json_skip_blanks(&s);
  if (hts_span_first(s) != '{')
    return json_fail(why, "an object was expected");
  s = hts_span_skip(s, 1);
  json_skip_blanks(&s);
  if (hts_span_first(s) == '}') {
    s = hts_span_skip(s, 1);
  } else {
    for (;;) {
      json_member *m;
      size_t i;

      if (obj->n == JSON_MEMBERS_MAX)
        return json_fail(why, "too many fields");
      m = &obj->m[obj->n];
      json_skip_blanks(&s);
      if (!json_string(&s, &m->key, why))
        return HTS_FALSE;
      for (i = 0; i < obj->n; i++)
        if (strcmp(StringBuff(obj->m[i].key), StringBuff(m->key)) == 0)
          return json_fail(why, "duplicate key");
      json_skip_blanks(&s);
      if (hts_span_first(s) != ':')
        return json_fail(why, "':' was expected");
      s = hts_span_skip(s, 1);
      json_skip_blanks(&s);
      if (!json_value(&s, m, why))
        return HTS_FALSE;
      obj->n++;
      json_skip_blanks(&s);
      if (hts_span_first(s) == '}') {
        s = hts_span_skip(s, 1);
        break;
      }
      if (hts_span_first(s) != ',')
        return json_fail(why, "',' or '}' was expected");
      s = hts_span_skip(s, 1);
    }
  }
  json_skip_blanks(&s);
  if (!hts_span_empty(s))
    return json_fail(why, "text after the object");
  return HTS_TRUE;
}

/* ------------------------------------------------------------ */
/* Requests and replies                                         */
/* ------------------------------------------------------------ */

/* Set req's error to code, with message msg and the clipped subject. */
static void request_fail(hts_control_request *req, hts_control_error code,
                         const char *msg, const char *subject) {
  req->error = code;
  StringCopy(req->message, msg);
  if (subject != NULL) {
    StringCatN(req->message, subject, CONTROL_NAME_MAX);
  }
}

/* Keep the id and the cmd of obj in req, when they are valid. */
static void request_names(json_object *obj, hts_control_request *req) {
  const json_member *const id = json_find(obj, "id");
  const json_member *const cmd = json_find(obj, "cmd");

  if (id != NULL && id->type == JSON_STRING &&
      StringLength(id->str) <= CONTROL_NAME_MAX) {
    hts_json_string(&req->id, StringBuff(id->str));
  } else if (id != NULL && id->type == JSON_INT) {
    char num[32];

    snprintf(num, sizeof(num), LLintP, id->num);
    StringCopy(req->id, num);
  }
  if (cmd != NULL && cmd->type == JSON_STRING &&
      StringLength(cmd->str) <= CONTROL_NAME_MAX)
    StringCopy(req->cmd, StringBuff(cmd->str));
}

/* Take the URLs of an add_url from m into req. */
static void request_urls(json_member *m, hts_control_request *req) {
  size_t i;

  if (m == NULL || m->type != JSON_ARRAY) {
    request_fail(req, HTS_CONTROL_BAD_ARG, "urls must be an array of strings",
                 NULL);
    return;
  }
  if (m->count == 0) {
    request_fail(req, HTS_CONTROL_BAD_ARG, "urls is empty", NULL);
    return;
  }
  if (m->count > CONTROL_URLS_MAX) {
    request_fail(req, HTS_CONTROL_LIMIT,
                 "urls holds at most " CONTROL_STR(CONTROL_URLS_MAX) " URLs",
                 NULL);
    return;
  }
  for (i = 0; i < m->count; i++) {
    if (m->list[i][0] == '\0') {
      request_fail(req, HTS_CONTROL_BAD_ARG, "a URL is empty", NULL);
      return;
    }
  }
  req->list = m->list;
  req->count = m->count;
  m->list = NULL;
  m->count = 0;
}

/* Take the rules of a setfilters from m into req, as the engine stores
   them. */
static void request_rules(const json_member *m, hts_control_request *req) {
  char **list;
  size_t i;

  if (m == NULL || m->type != JSON_ARRAY) {
    request_fail(req, HTS_CONTROL_BAD_ARG, "rules must be an array of strings",
                 NULL);
    return;
  }
  if (m->count > CONTROL_RULES_MAX) {
    request_fail(req, HTS_CONTROL_LIMIT,
                 "rules holds at most " CONTROL_STR(CONTROL_RULES_MAX) " rules",
                 NULL);
    return;
  }
  for (i = 0; i < m->count; i++) {
    if (!hts_filter_rule_ok(m->list[i])) {
      request_fail(req, HTS_CONTROL_BAD_RULE, "bad rule ", m->list[i]);
      return;
    }
  }
  if ((list = (char **) calloct(m->count + 1, sizeof(char *))) == NULL) {
    request_fail(req, HTS_CONTROL_NO_MEMORY, "out of memory", NULL);
    return;
  }
  for (i = 0; i < m->count; i++) {
    if ((list[i] = hts_filter_rule_copy(m->list[i])) == NULL) {
      hts_addurl_free(list);
      request_fail(req, HTS_CONTROL_NO_MEMORY, "out of memory", NULL);
      return;
    }
  }
  req->list = list;
  req->count = m->count;
}

/* Does verb take the field key? */
static hts_boolean field_of_verb(hts_control_verb verb, hts_span key) {
  hts_span rest = hts_span_of(verb_fields[verb]), word;

  while (hts_span_next_in(&rest, ' ', &word))
    if (hts_span_eq(word, key))
      return HTS_TRUE;
  return HTS_FALSE;
}

/* Read the field key of obj, an integer from 1 to max, into *out, or 0 when
   it is missing. Return HTS_FALSE and fail req when it is not valid. */
static hts_boolean request_positive(json_object *obj, const char *key,
                                    LLint max, LLint *out,
                                    hts_control_request *req) {
  const json_member *const m = json_find(obj, key);
  char msg[128];

  *out = 0;
  if (m == NULL)
    return HTS_TRUE;
  if (m->type == JSON_INT && m->num >= 1 && m->num <= max) {
    *out = m->num;
    return HTS_TRUE;
  }
  snprintf(msg, sizeof(msg), "%s must be an integer from 1 to " LLintP, key,
           max);
  request_fail(req, HTS_CONTROL_BAD_ARG, msg, NULL);
  return HTS_FALSE;
}

/* Take the budgets of a step from obj into req. */
static void request_step(json_object *obj, hts_control_request *req) {
  if (request_positive(obj, "files", CONTROL_COUNT_MAX, &req->files, req) &&
      request_positive(obj, "bytes", CONTROL_BYTES_MAX, &req->bytes, req) &&
      request_positive(obj, "seconds", CONTROL_COUNT_MAX, &req->seconds, req) &&
      req->files == 0 && req->bytes == 0 && req->seconds == 0)
    request_fail(req, HTS_CONTROL_BAD_ARG, "step needs files, bytes or seconds",
                 NULL);
}

/* Read the name field of obj into req's breakpoint. */
static hts_boolean request_name(json_object *obj, hts_control_request *req) {
  const json_member *const m = json_find(obj, "name");

  if (m == NULL || m->type != JSON_STRING || StringLength(m->str) == 0 ||
      StringLength(m->str) > CONTROL_NAME_MAX) {
    request_fail(
        req, HTS_CONTROL_BAD_ARG,
        "name must be a string of 1 to " CONTROL_STR(CONTROL_NAME_MAX) " bytes",
        NULL);
    return HTS_FALSE;
  }
  StringCopy(req->brk.name, StringBuff(m->str));
  return HTS_TRUE;
}

/* Store prefix and the glob of field m as a rule in *rule. Return HTS_FALSE
   and fail req when it is not a valid glob. */
static hts_boolean request_glob(const json_member *m, const char *prefix,
                                char **rule, hts_control_request *req) {
  String text = STRING_EMPTY;

  if (m->type == JSON_STRING && StringLength(m->str) != 0 &&
      !hts_starts_with_ci(StringBuff(m->str), "mime:")) {
    StringCopy(text, prefix);
    StringCat(text, StringBuff(m->str));
    *rule = hts_filter_rule_copy(StringBuff(text));
  }
  StringFree(text);
  if (*rule == NULL) {
    request_fail(req, HTS_CONTROL_BAD_ARG, "bad glob in ", StringBuff(m->key));
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Read a status field: a code from 100 to 599, a class such as "5xx", or
   "error". */
static hts_boolean request_status(const json_member *m,
                                  hts_control_request *req) {
  const char *const s = m->type == JSON_STRING ? StringBuff(m->str) : "";

  if (m->type == JSON_INT && m->num >= 100 && m->num <= 599) {
    req->brk.status_is = HTS_BREAK_STATUS_CODE;
    req->brk.status = (int) m->num;
    return HTS_TRUE;
  }
  if (m->type == JSON_STRING && StringLength(m->str) == 3 && s[0] >= '1' &&
      s[0] <= '5' && strcmp(s + 1, "xx") == 0) {
    req->brk.status_is = HTS_BREAK_STATUS_CLASS;
    req->brk.status = s[0] - '0';
    return HTS_TRUE;
  }
  if (m->type == JSON_STRING && strcmp(s, "error") == 0) {
    req->brk.status_is = HTS_BREAK_STATUS_ERROR;
    return HTS_TRUE;
  }
  request_fail(req, HTS_CONTROL_BAD_ARG,
               "status must be a code from 100 to 599, a class such as "
               "\"5xx\", or \"error\"",
               NULL);
  return HTS_FALSE;
}

/* Read a reason field: the name of a refusal. */
static hts_boolean request_reason(const json_member *m,
                                  hts_control_request *req) {
  int i;

  for (i = HTS_REFUSAL_NONE + 1;
       m->type == JSON_STRING && i < HTS_REFUSAL_COUNT; i++) {
    if (strcmp(StringBuff(m->str), hts_refusal_name((hts_refusal) i)) == 0) {
      req->brk.reason = (hts_refusal) i;
      return HTS_TRUE;
    }
  }
  request_fail(req, HTS_CONTROL_BAD_ARG, "reason must name a refusal", NULL);
  return HTS_FALSE;
}

/* Take a breakpoint from obj into req. */
static void request_breakpoint(json_object *obj, hts_control_request *req) {
  const json_member *const on = json_find(obj, "on");
  const json_member *m;
  int which;

  if (!request_name(obj, req))
    return;
  which = on != NULL && on->type == JSON_STRING
              ? hts_span_index(hts_span_of(StringBuff(on->str)), break_on_names)
              : -1;
  if (which < 0) {
    request_fail(req, HTS_CONTROL_BAD_ARG,
                 "on must be fetched, queued or refused", NULL);
    return;
  }
  req->brk.on = (hts_break_on) which;
  /* status and mime describe a fetch, reason a refusal */
  if ((req->brk.on != HTS_BREAK_FETCHED &&
       (json_find(obj, "status") != NULL || json_find(obj, "mime") != NULL)) ||
      (req->brk.on != HTS_BREAK_REFUSED && json_find(obj, "reason") != NULL)) {
    request_fail(req, HTS_CONTROL_BAD_ARG,
                 "status and mime need on fetched, and reason on refused",
                 NULL);
    return;
  }
  if ((m = json_find(obj, "url")) != NULL &&
      !request_glob(m, "+", &req->brk.url, req))
    return;
  if ((m = json_find(obj, "mime")) != NULL &&
      !request_glob(m, "+mime:", &req->brk.mime, req))
    return;
  if ((m = json_find(obj, "status")) != NULL && !request_status(m, req))
    return;
  if ((m = json_find(obj, "reason")) != NULL && !request_reason(m, req))
    return;
  if (request_positive(obj, "count", CONTROL_COUNT_MAX, &req->brk.count, req) &&
      req->brk.count == 0)
    req->brk.count = 1;
}

/* Take the name, or all, of a clear_breakpoint from obj into req. */
static void request_clear(json_object *obj, hts_control_request *req) {
  const json_member *const all = json_find(obj, "all");

  if (all != NULL && (all->type != JSON_BOOL || !all->flag)) {
    request_fail(req, HTS_CONTROL_BAD_ARG, "all must be true", NULL);
    return;
  }
  if (all != NULL && json_find(obj, "name") != NULL) {
    request_fail(req, HTS_CONTROL_BAD_ARG, "give name or all, not both", NULL);
    return;
  }
  req->all = all != NULL;
  if (!req->all)
    (void) request_name(obj, req); /* a failure is in req */
}

/* Check the fields of a parsed request, and set its verb. */
static void request_check(json_object *obj, hts_control_request *req) {
  const json_member *const v = json_find(obj, "v");
  const json_member *const cmd = json_find(obj, "cmd");
  const json_member *keep;
  int verb;
  size_t i;

  if (v == NULL || v->type != JSON_INT || v->num != 1) {
    request_fail(req, HTS_CONTROL_BAD_REQUEST, "v must be 1", NULL);
    return;
  }
  if (StringLength(req->id) == 0) {
    request_fail(
        req, HTS_CONTROL_BAD_REQUEST,
        json_find(obj, "id") == NULL
            ? "id is missing"
            : "id must be an integer or a string of at most " CONTROL_STR(
                  CONTROL_NAME_MAX) " bytes",
        NULL);
    return;
  }
  if (cmd == NULL || cmd->type != JSON_STRING) {
    request_fail(req, HTS_CONTROL_BAD_REQUEST,
                 cmd == NULL ? "cmd is missing" : "cmd must be a string", NULL);
    return;
  }
  if (StringLength(req->cmd) == 0) {
    request_fail(req, HTS_CONTROL_UNKNOWN_CMD, "unknown command ",
                 StringBuff(cmd->str));
    return;
  }
  verb = hts_span_index(hts_span_of(StringBuff(req->cmd)), verb_names);
  if (verb < 0) {
    request_fail(req, HTS_CONTROL_UNKNOWN_CMD, "unknown command ",
                 StringBuff(req->cmd));
    return;
  }
  req->verb = (hts_control_verb) verb;
  for (i = 0; i < obj->n; i++) {
    const char *const key = StringBuff(obj->m[i].key);

    if (strcmp(key, "v") != 0 && strcmp(key, "id") != 0 &&
        strcmp(key, "cmd") != 0 &&
        !field_of_verb(req->verb, hts_span_of(key))) {
      request_fail(req, HTS_CONTROL_BAD_REQUEST, "unknown field ", key);
      return;
    }
  }
  keep = json_find(obj, "keep_resume");
  if (keep != NULL && keep->type != JSON_BOOL) {
    request_fail(req, HTS_CONTROL_BAD_ARG, "keep_resume must be true or false",
                 NULL);
    return;
  }
  req->keep_resume = keep != NULL ? keep->flag : HTS_FALSE;
  if (req->verb == HTS_CONTROL_ADD_URL)
    request_urls(json_find(obj, "urls"), req);
  else if (req->verb == HTS_CONTROL_SETFILTERS)
    request_rules(json_find(obj, "rules"), req);
  else if (req->verb == HTS_CONTROL_STEP)
    request_step(obj, req);
  else if (req->verb == HTS_CONTROL_BREAKPOINT)
    request_breakpoint(obj, req);
  else if (req->verb == HTS_CONTROL_CLEAR_BREAKPOINT)
    request_clear(obj, req);
}

void hts_control_parse(hts_span line, hts_control_request *req) {
  json_object obj;
  String why = STRING_EMPTY;

  memset(req, 0, sizeof(*req));
  memset(&obj, 0, sizeof(obj));
  if (json_object_parse(line, &obj, &why)) {
    request_names(&obj, req);
    request_check(&obj, req);
  } else {
    request_names(&obj, req);
    request_fail(req, HTS_CONTROL_BAD_JSON, StringBuff(why), NULL);
  }
  StringFree(why);
  json_object_free(&obj);
}

static void breakpoint_free(hts_breakpoint *b) {
  StringFree(b->name);
  freet(b->url);
  freet(b->mime);
}

/* Does the url rule of b take the link of ev? */
static hts_boolean break_url_matches(const hts_breakpoint *b,
                                     const hts_break_event *ev) {
  char *rule[1];

  rule[0] = b->url;
  if (ev->adr != NULL)
    return filters_match_url(rule, 1, ev->adr, ev->fil, NULL) == 1;
  return ev->text != NULL &&
         fa_strjoker(HTS_JOKER_URL, rule, 1, ev->text, NULL, NULL, NULL) == 1;
}

/* Did the fetch that ended with status get no HTTP answer at all? */
static hts_boolean status_is_unanswered(int status) {
  if (!statuscode_is_internal(status))
    return HTS_FALSE;
  switch ((BackStatusCode) status) {
  case STATUSCODE_TIMEOUT:
  case STATUSCODE_SLOW:
  case STATUSCODE_CONNERROR:
  case STATUSCODE_NON_FATAL: /* DNS, TLS verification, unsupported scheme */
  case STATUSCODE_SSL_HANDSHAKE:
    return HTS_TRUE;
  /* the server answered, or the failure is local */
  case STATUSCODE_INVALID: /* also a cancel or a decoding failure */
  case STATUSCODE_TOO_BIG:
  case STATUSCODE_TEST_OK:
  case STATUSCODE_EXCLUDED:
  case STATUSCODE_IO_FATAL:
  case STATUSCODE_IO_ERROR:
  case STATUSCODE_CHALLENGE:
  case STATUSCODE_ADDR_REFUSED:
    return HTS_FALSE;
  }
  return HTS_FALSE;
}

/* Does the status of b take the status of ev? */
static hts_boolean break_status_matches(const hts_breakpoint *b,
                                        const hts_break_event *ev) {
  switch (b->status_is) {
  case HTS_BREAK_STATUS_ANY:
    return HTS_TRUE;
  case HTS_BREAK_STATUS_CODE:
    return ev->status == b->status;
  case HTS_BREAK_STATUS_CLASS:
    return ev->status / 100 == b->status;
  case HTS_BREAK_STATUS_ERROR:
    return status_is_unanswered(ev->status);
  }
  return HTS_FALSE;
}

hts_boolean hts_breakpoint_hit(hts_breakpoint *b, const hts_break_event *ev) {
  char *rule[1];

  if (ev->on != b->on)
    return HTS_FALSE;
  if (b->url != NULL && !break_url_matches(b, ev))
    return HTS_FALSE;
  if (b->mime != NULL) {
    rule[0] = b->mime;
    if (ev->mime == NULL ||
        fa_strjoker(HTS_JOKER_MIME, rule, 1, ev->mime, NULL, NULL, NULL) != 1)
      return HTS_FALSE;
  }
  if (!break_status_matches(b, ev) ||
      (b->reason != HTS_REFUSAL_NONE && ev->reason != b->reason))
    return HTS_FALSE;
  /* one-shot: the caller removes it when it fires */
  return ++b->hits == b->count;
}

void hts_control_request_free(hts_control_request *req) {
  breakpoint_free(&req->brk);
  StringFree(req->message);
  StringFree(req->id);
  StringFree(req->cmd);
  hts_addurl_free(req->list);
  req->list = NULL;
  req->count = 0;
}

/* Append ,"id":...,"cmd":... */
static void reply_head(const hts_control_request *req, String *fields) {
  StringCat(*fields, ",\"id\":");
  StringCat(*fields, StringNotEmpty(req->id) ? StringBuff(req->id) : "null");
  hts_json_field_string(fields, "cmd", StringBuff(req->cmd));
}

void hts_control_reply_error(const hts_control_request *req, String *fields) {
  reply_head(req, fields);
  StringCat(*fields, ",\"ok\":false,\"error\":{\"code\":");
  hts_json_string(fields, error_names[req->error]);
  StringCat(*fields, ",\"message\":");
  hts_json_string(fields, StringBuff(req->message));
  StringCat(*fields, "}");
}

/* ------------------------------------------------------------ */
/* The file reader                                              */
/* ------------------------------------------------------------ */

/* A file written this many seconds before it was read cannot change again
   without changing its mtime, whatever the timestamp granularity. */
#define CONTROL_SETTLE_S 2

/* The file is read again this often whatever its stat says: a copy that keeps
   the mtime, or a server clock behind ours, can hide a change from it. */
#define CONTROL_REREAD_MS 1000

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif

/* Id keys differ from line keys in this bit pattern, so the two are unlikely
   to meet. */
#define CONTROL_ID_KEY 0x9e3779b97f4a7c15ULL

#define SIP_ROTL(x, b) (((x) << (b)) | ((x) >> (64 - (b))))

/* SipHash adds modulo 2^64. */
static HTS_WRAPS void sip_round(uint64_t v[4]) {
  v[0] += v[1];
  v[1] = SIP_ROTL(v[1], 13);
  v[1] ^= v[0];
  v[0] = SIP_ROTL(v[0], 32);
  v[2] += v[3];
  v[3] = SIP_ROTL(v[3], 16);
  v[3] ^= v[2];
  v[0] += v[3];
  v[3] = SIP_ROTL(v[3], 21);
  v[3] ^= v[0];
  v[2] += v[1];
  v[1] = SIP_ROTL(v[1], 17);
  v[1] ^= v[2];
  v[2] = SIP_ROTL(v[2], 32);
}

uint64_t hts_control_siphash24(const uint64_t k[2], hts_span s) {
  uint64_t v[4];
  uint64_t m;
  size_t i, j;

  v[0] = k[0] ^ 0x736f6d6570736575ULL;
  v[1] = k[1] ^ 0x646f72616e646f6dULL;
  v[2] = k[0] ^ 0x6c7967656e657261ULL;
  v[3] = k[1] ^ 0x7465646279746573ULL;
  for (i = 0; i + 8 <= s.len; i += 8) {
    for (m = 0, j = 0; j < 8; j++)
      m |= (uint64_t) (unsigned char) s.p[i + j] << (8 * j);
    v[3] ^= m;
    sip_round(v);
    sip_round(v);
    v[0] ^= m;
  }
  for (m = (uint64_t) s.len << 56, j = 0; i + j < s.len; j++)
    m |= (uint64_t) (unsigned char) s.p[i + j] << (8 * j);
  v[3] ^= m;
  sip_round(v);
  sip_round(v);
  v[0] ^= m;
  v[2] ^= 0xff;
  for (j = 0; j < 4; j++)
    sip_round(v);
  return v[0] ^ v[1] ^ v[2] ^ v[3];
}

void hts_control_reader_key(hts_control_reader *r) {
  if (r->keyed)
    return;
  if (!hts_random_bytes(r->key, sizeof(r->key))) {
    const hts_mono now = hts_mono_now();

    r->key[0] = (uint64_t) (uintptr_t) r ^ 0x9e3779b97f4a7c15ULL;
    memcpy(&r->key[1], &now, hts_min_size(sizeof(now), sizeof(r->key[1])));
  }
  r->keyed = HTS_TRUE;
}

/* The 64-bit key of the bytes of s. */
static uint64_t seen_key(hts_control_reader *r, hts_span s) {
  hts_control_reader_key(r);
  return hts_control_siphash24(r->key, s);
}

/* Add key to r's seen set, and say whether it was new. Out of memory, a key
   counts as new. */
static hts_boolean reader_mark(hts_control_reader *r, uint64_t key) {
  size_t i;

  key = key != 0 ? key : 1; /* 0 marks a free slot */
  if (r->seen_count >= r->seen_cap / 2) {
    const size_t cap = r->seen_cap != 0 ? r->seen_cap * 2 : 64;
    uint64_t *const slots = calloct(cap, sizeof(*slots));

    if (slots == NULL && r->seen_count + 1 >= r->seen_cap)
      return HTS_TRUE;
    if (slots != NULL) {
      for (i = 0; i < r->seen_cap; i++) {
        size_t j;

        if (r->seen[i] == 0)
          continue;
        for (j = r->seen[i] & (cap - 1); slots[j] != 0; j = (j + 1) & (cap - 1))
          ;
        slots[j] = r->seen[i];
      }
      freet(r->seen);
      r->seen = slots;
      r->seen_cap = cap;
    }
  }
  for (i = key & (r->seen_cap - 1); r->seen[i] != 0;
       i = (i + 1) & (r->seen_cap - 1))
    if (r->seen[i] == key)
      return HTS_FALSE;
  r->seen[i] = key;
  r->seen_count++;
  return HTS_TRUE;
}

/* Run fn on line unless r has seen its bytes or its id. */
static void reader_line(hts_control_reader *r, hts_span line,
                        hts_control_line_fn fn, void *arg) {
  hts_control_request req;

  /* the same bytes cannot run again: skip them before parsing */
  if (!reader_mark(r, seen_key(r, line)))
    return;
  r->parses++;
  if (line.len > HTS_CONTROL_LINE_MAX) {
    memset(&req, 0, sizeof(req));
    request_fail(&req, HTS_CONTROL_TOO_LONG,
                 "the line is over " CONTROL_STR(HTS_CONTROL_LINE_MAX) " bytes",
                 NULL);
  } else {
    hts_control_parse(line, &req);
  }
  if (!StringNotEmpty(req.id) ||
      reader_mark(r, seen_key(r, hts_span_at(StringBuff(req.id),
                                             StringLength(req.id))) ^
                         CONTROL_ID_KEY))
    fn(arg, line, &req);
  hts_control_request_free(&req);
}

void hts_control_reader_feed(hts_control_reader *r, hts_span text,
                             hts_control_line_fn fn, void *arg) {
  for (;;) {
    const size_t nl = hts_span_find(text, '\n');
    hts_span line;

    if (nl >= text.len)
      break;
    line = hts_span_at(text.p, nl);
    text = hts_span_skip(text, nl + 1);
    if (hts_span_last(line) == '\r')
      line.len--;
    if (line.len != 0)
      reader_line(r, line, fn, arg);
  }
}

static hts_boolean meta_same(const hts_control_meta *a,
                             const hts_control_meta *b) {
  return a->size == b->size && a->mtime == b->mtime &&
         a->mtime_ns == b->mtime_ns && a->device == b->device &&
         a->node == b->node;
}

#ifdef _WIN32
/* Fill m from the open handle h. */
static hts_boolean handle_meta(HANDLE h, hts_control_meta *m,
                               DWORD *attributes) {
  BY_HANDLE_FILE_INFORMATION info;
  uint64_t t;

  if (!GetFileInformationByHandle(h, &info))
    return HTS_FALSE;
  /* 100 ns units since 1601 */
  t = ((uint64_t) info.ftLastWriteTime.dwHighDateTime << 32) |
      info.ftLastWriteTime.dwLowDateTime;
  m->size = (LLint) (((uint64_t) info.nFileSizeHigh << 32) | info.nFileSizeLow);
  m->mtime = (LLint) (t / 10000000) - (LLint) 11644473600;
  m->mtime_ns = (long) (t % 10000000) * 100;
  m->device = info.dwVolumeSerialNumber;
  m->node = ((uint64_t) info.nFileIndexHigh << 32) | info.nFileIndexLow;
  m->links = info.nNumberOfLinks;
  *attributes = info.dwFileAttributes;
  return HTS_TRUE;
}
#endif

/* Open the command file path, without following a link or waiting on a FIFO,
   for reading, or with create for reading, writing and creating it. Fill m.
   -1 with errno set when it cannot be opened, and EINVAL when it is not a
   plain file. */
static int control_open(const char *path, hts_boolean create,
                        hts_control_meta *m) {
#ifdef _WIN32
  LPWSTR wpath = hts_pathToUCS2(path);
  HANDLE h;
  DWORD attributes = 0;
  int fd;

  if (wpath == NULL) {
    errno = EINVAL;
    return -1;
  }
  /* a link is opened as itself, so its attributes show it */
  SetLastError(0);
  h = CreateFileW(wpath, create ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                  create ? OPEN_ALWAYS : OPEN_EXISTING,
                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
  m->created = create && h != INVALID_HANDLE_VALUE &&
               GetLastError() != ERROR_ALREADY_EXISTS;
  freet(wpath);
  if (h == INVALID_HANDLE_VALUE) {
    const DWORD err = GetLastError();

    errno = err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND ? ENOENT
                                                                       : EACCES;
    return -1;
  }
  if (GetFileType(h) != FILE_TYPE_DISK || !handle_meta(h, m, &attributes) ||
      (attributes &
       (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) {
    CloseHandle(h);
    errno = EINVAL;
    return -1;
  }
  fd =
      _open_osfhandle((intptr_t) h, _O_BINARY | (create ? _O_RDWR : _O_RDONLY));
  if (fd == -1)
    CloseHandle(h);
  return fd;
#else
  const int flags = O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC;
  struct stat st;
  /* O_EXCL tells a file made here from one that was there */
  int fd =
      create ? open(path, O_RDWR | O_CREAT | O_EXCL | flags, S_IRUSR | S_IWUSR)
             : -1;

  m->created = fd != -1;
  if (fd == -1)
    fd = open(path, (create ? O_RDWR : O_RDONLY) | flags);
  if (fd == -1) {
    const int err = errno;

    /* the errno for a link or a FIFO differs by system (Hurd, BSDs) */
    errno = lstat(path, &st) == 0 && !S_ISREG(st.st_mode) ? EINVAL : err;
    return -1;
  }
  if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
    close(fd);
    errno = EINVAL;
    return -1;
  }
  m->size = (LLint) st.st_size;
  m->mtime = (LLint) st.st_mtime;
#if defined(HAVE_STRUCT_STAT_ST_MTIM_TV_NSEC)
  m->mtime_ns = (long) st.st_mtim.tv_nsec;
#elif defined(HAVE_STRUCT_STAT_ST_MTIMESPEC_TV_NSEC)
  m->mtime_ns = (long) st.st_mtimespec.tv_nsec;
#else
  m->mtime_ns = 0;
#endif
  m->device = (uint64_t) st.st_dev;
  m->node = (uint64_t) st.st_ino;
  m->links = (unsigned long) st.st_nlink;
  return fd;
#endif
}

static void control_close(int fd) {
#ifdef _WIN32
  (void) _close(fd);
#else
  (void) close(fd);
#endif
}

/* Read up to cap bytes of fd into buf, setting *n to the count read. */
static hts_boolean control_read(int fd, char *buf, size_t cap, size_t *n) {
  *n = 0;
  while (*n < cap) {
#ifdef _WIN32
    const int got = _read(
        fd, buf + *n, (unsigned int) hts_min_size(cap - *n, (size_t) INT_MAX));
#else
    const ssize_t got = read(fd, buf + *n, cap - *n);
#endif

    if (got < 0 && errno == EINTR)
      continue;
    if (got < 0)
      return HTS_FALSE;
    if (got == 0)
      break;
    *n += (size_t) got;
  }
  return HTS_TRUE;
}

/* Is every line of text that is not blank a valid command? */
static hts_boolean holds_only_commands(hts_span text) {
  while (!hts_span_empty(text)) {
    const size_t nl = hts_span_find(text, '\n');
    const hts_span line = hts_span_at(text.p, hts_min_size(nl, text.len));
    hts_span rest = line;
    hts_control_request req;
    hts_boolean valid;

    text = hts_span_skip(text, hts_min_size(nl + 1, text.len));
    /* the parse skips the same blanks around a command */
    json_skip_blanks(&rest);
    if (hts_span_empty(rest))
      continue;
    if (line.len > HTS_CONTROL_LINE_MAX)
      return HTS_FALSE;
    hts_control_parse(line, &req);
    valid = req.error == HTS_CONTROL_OK;
    hts_control_request_free(&req);
    if (!valid)
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

static const char *const file_why[HTS_CONTROL_FILE_STATUS_COUNT] = {
    [HTS_CONTROL_FILE_OK] = "is usable",
    [HTS_CONTROL_FILE_UNUSABLE] = "cannot be created, opened or read",
    [HTS_CONTROL_FILE_NOT_PLAIN] = "is not a plain file: a link, a FIFO, a "
                                   "folder, or a file with several names",
    [HTS_CONTROL_FILE_FOREIGN] = "exists and holds something else than "
                                 "commands; remove it or pick another name",
    [HTS_CONTROL_FILE_IN_OUTPUT] = "is in a folder the crawl writes; pick a "
                                   "file outside the -O, WARC and cookie jar "
                                   "folders",
    [HTS_CONTROL_FILE_CRAWL_FILE] =
        "is a file the crawl writes: the --cookies-file jar, a debug file, or "
        "what a link right inside an -O folder leads to"};

const char *hts_control_file_why(hts_control_file_status status) {
  return file_why[status];
}

/* Does the folder of the file path exist? A bare name is in the current one. */
static hts_boolean control_folder_exists(const char *path) {
  String local = STRING_EMPTY;
  hts_boolean exists;

  if (path[0] == '\0')
    return HTS_FALSE;
#ifdef _WIN32
  if (strpbrk(path, "/\\") == NULL) {
    /* "c:x" is in the working folder of drive c: */
    if (path[1] == ':') {
      StringCopyN(local, path, 2);
      path += 2;
    }
    StringCat(local, "./");
  }
#else
  if (strchr(path, '/') == NULL)
    StringCopy(local, "./");
#endif
  StringCat(local, path);
  exists = dir_exists(StringBuff(local));
  StringFree(local);
  return exists;
}

hts_control_file_status hts_control_file_prepare(const char *path,
                                                 hts_boolean start,
                                                 hts_control_meta *made) {
  hts_control_meta m;
  hts_control_file_status status = HTS_CONTROL_FILE_OK;
  char *buf = NULL;
  size_t n = 0;
  int fd;

  memset(&m, 0, sizeof(m));
  fd = control_open(path, start, &m);
  if (made != NULL)
    memset(made, 0, sizeof(*made));
  if (fd == -1) {
    /* the start creates a missing file in a folder that exists */
    if (!start && errno == ENOENT && control_folder_exists(path))
      return HTS_CONTROL_FILE_OK;
    return errno == EINVAL ? HTS_CONTROL_FILE_NOT_PLAIN
                           : HTS_CONTROL_FILE_UNUSABLE;
  }
  /* another name would let a write through it change the commands */
  if (m.links != 1) {
    status = HTS_CONTROL_FILE_NOT_PLAIN;
  } else if (m.size > HTS_CONTROL_FILE_MAX) {
    status = HTS_CONTROL_FILE_FOREIGN;
  } else if ((buf = malloct((size_t) m.size + 1)) == NULL ||
             !control_read(fd, buf, (size_t) m.size, &n)) {
    status = HTS_CONTROL_FILE_UNUSABLE;
  } else if (!holds_only_commands(hts_span_at(buf, n))) {
    status = HTS_CONTROL_FILE_FOREIGN;
  } else if (start && m.size != 0) {
#ifdef _WIN32
    if (_chsize_s(fd, 0) != 0)
#else
    if (ftruncate(fd, 0) != 0)
#endif
      status = HTS_CONTROL_FILE_UNUSABLE;
  }
  freet(buf);
  control_close(fd);
  if (made != NULL)
    *made = m;
  return status;
}

/* Set folder to the folder part of path, ending with its separator, and
   return the name after it. */
static const char *control_split(const char *path, String *folder) {
  const char *name = path;
  const char *p;

  for (p = path; *p != '\0'; p++)
    if (*p == '/' || *p == '\\')
      name = p + 1;
  StringCopyN(*folder, path, (size_t) (name - path));
  return name;
}

/* Is name a file the crawl writes in the current folder: hts-debug.txt, or a
   --catchurl hts-post<N>? */
static hts_boolean control_engine_name(const char *name) {
  const hts_span post = hts_span_of("hts-post");
  const hts_span s = hts_span_of(name);

  return hts_streq_ci(name, "hts-debug.txt") ||
         (hts_span_starts_with_ci(s, post) && s.len > post.len &&
          hts_span_is_digits(hts_span_skip(s, post.len)));
}

#ifdef _WIN32
/* Set out to path made absolute, with "." and ".." applied and '/' as the
   separator. */
static hts_boolean control_resolve(const char *path, String *out) {
  wchar_t full[HTS_URLMAXSIZE * 2];
  LPWSTR wpath = hts_pathToUCS2(path[0] != '\0' ? path : ".");
  char *utf8 = NULL;
  char *p;

  if (wpath != NULL &&
      _wfullpath(full, wpath, sizeof(full) / sizeof(full[0])) != NULL)
    utf8 = hts_convertUCS2StringToUTF8(full, -1);
  freet(wpath);
  if (utf8 == NULL)
    return HTS_FALSE;
  for (p = utf8; *p != '\0'; p++)
    if (*p == '\\')
      *p = '/';
  StringCopy(*out, utf8);
  freet(utf8);
  return HTS_TRUE;
}

/* Is path, resolved, the folder root or below it? Case is ignored, as
   Windows does. A root that cannot be resolved holds everything. */
static hts_boolean control_inside(const String *path, const char *root) {
  String r = STRING_EMPTY;
  hts_boolean inside = HTS_TRUE;

  if (control_resolve(root, &r)) {
    size_t len = StringLength(r);

    /* _wfullpath() keeps the separator a drive root or the -O value ends
       with */
    while (len > 0 && StringBuff(r)[len - 1] == '/')
      len--;
    inside = StringLength(*path) >= len &&
             hts_strncasecmp(StringBuff(*path), StringBuff(r), len) == 0 &&
             (StringBuff(*path)[len] == '/' || StringBuff(*path)[len] == '\0');
  }
  StringFree(r);
  return inside;
}

hts_boolean hts_same_file(const char *a, const char *b) {
  String ra = STRING_EMPTY, rb = STRING_EMPTY;
  const hts_boolean same = !control_resolve(a, &ra) ||
                           !control_resolve(b, &rb) ||
                           hts_streq_ci(StringBuff(ra), StringBuff(rb));

  StringFree(ra);
  StringFree(rb);
  return same;
}

typedef struct control_output {
  const String *path; /* the command file, resolved */
  hts_boolean in;
} control_output;

static hts_boolean output_check(void *arg, const char *folder,
                                hts_boolean links) {
  control_output *const c = (control_output *) arg;

  (void) links;
  c->in = c->in || control_inside(c->path, folder);
  return HTS_TRUE;
}

/* Is the command file of opt in a folder its crawl writes, as
   hts_write_folders() lists them? Links are not followed. */
static hts_boolean control_in_output(const httrackp *opt) {
  String folder = STRING_EMPTY, path = STRING_EMPTY;
  const char *const name =
      control_split(StringBuff(opt->control_file), &folder);
  control_output c = {.path = &path, .in = HTS_TRUE};

  if (control_resolve(StringBuff(folder), &path)) {
    if (StringBuff(path)[StringLength(path) - 1] != '/')
      StringAddchar(path, '/');
    StringCat(path, name);
    c.in = HTS_FALSE;
    if (!hts_write_folders(opt, output_check, &c))
      c.in = HTS_TRUE;
  }
  StringFree(folder);
  StringFree(path);
  return c.in;
}
#else
typedef struct control_folder {
  dev_t device;
  ino_t node;
} control_folder;

/* The folders a crawl writes in, by identity, so that a link or a case
   variant of a name still finds them. */
typedef struct control_roots {
  TypedArray(control_folder) folders;
  hts_boolean failed; /* one could not be looked at, so any file is in them */
} control_roots;

static void roots_add_stat(control_roots *roots, const struct stat *st) {
  const control_folder f = {.device = st->st_dev, .node = st->st_ino};

  if (!TypedArrayPush(roots->folders, f))
    roots->failed = HTS_TRUE;
}

/* Add the folder path to roots. A folder that does not exist yet holds no
   file. */
static void roots_add(control_roots *roots, const char *path) {
  struct stat st;

  if (stat(path[0] != '\0' ? path : ".", &st) == 0)
    roots_add_stat(roots, &st);
  else if (errno != ENOENT && errno != ENOTDIR)
    roots->failed = HTS_TRUE;
}

static void roots_add_link(void *arg, const char *path,
                           const struct stat *target) {
  (void) path;
  if (target != NULL && S_ISDIR(target->st_mode))
    roots_add_stat((control_roots *) arg, target);
}

/* Is folder, or a folder above it, one of roots? One that cannot be looked
   at counts as one. */
static hts_boolean control_under(const char *folder,
                                 const control_roots *roots) {
  char real[HTS_PATH_MAX];

  if (roots->failed ||
      !hts_path_resolve_planned(folder[0] != '\0' ? folder : ".", real))
    return HTS_TRUE;
  for (;;) {
    struct stat st;
    char *slash;
    size_t i;

    if (stat(real, &st) == 0) {
      for (i = 0; i < TypedArraySize(roots->folders); i++)
        if (TypedArrayNth(roots->folders, i).device == st.st_dev &&
            TypedArrayNth(roots->folders, i).node == st.st_ino)
          return HTS_TRUE;
    } else if (errno != ENOENT && errno != ENOTDIR) {
      return HTS_TRUE;
    }
    if ((slash = strrchr(real, '/')) == NULL || real[1] == '\0')
      return HTS_FALSE;
    slash[slash == real ? 1 : 0] = '\0';
  }
}

hts_boolean hts_same_file(const char *a, const char *b) {
  char ra[HTS_PATH_MAX], rb[HTS_PATH_MAX];
  struct stat sa, sb;
  const hts_boolean a_exists = stat(a, &sa) == 0;
  const hts_boolean b_exists = stat(b, &sb) == 0;

  if (a_exists && b_exists)
    return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
  if (a_exists || b_exists)
    return HTS_FALSE;
  /* a case variant is the same file where names ignore case */
  return !hts_path_resolve_planned(a, ra) || !hts_path_resolve_planned(b, rb) ||
         hts_streq_ci(ra, rb);
}

static hts_boolean roots_add_folder(void *arg, const char *folder,
                                    hts_boolean links) {
  roots_add((control_roots *) arg, folder);
  if (links)
    hts_folder_links(folder, roots_add_link, arg);
  return HTS_TRUE;
}

/* Is the command file of opt in a folder its crawl writes, as
   hts_write_folders() lists them, or below a link right inside the -O
   folders? */
static hts_boolean control_in_output(const httrackp *opt) {
  control_roots roots;
  String folder = STRING_EMPTY;
  hts_boolean in;

  memset(&roots, 0, sizeof(roots));
  (void) control_split(StringBuff(opt->control_file), &folder);
  if (!hts_write_folders(opt, roots_add_folder, &roots))
    roots.failed = HTS_TRUE;
  in = control_under(StringBuff(folder), &roots);
  TypedArrayFree(roots.folders);
  StringFree(folder);
  return in;
}

typedef struct control_link_check {
  const char *path; /* the command file */
  hts_boolean hit;  /* a link leads to it, or might */
} control_link_check;

static void link_check(void *arg, const char *path, const struct stat *target) {
  control_link_check *const c = (control_link_check *) arg;
  char BIGSTK to[HTS_URLMAXSIZE * 2];
  String folder = STRING_EMPTY;
  ssize_t n;

  if (target != NULL) {
    if (!S_ISDIR(target->st_mode) && hts_same_file(c->path, path))
      c->hit = HTS_TRUE;
    return;
  }
  /* a write through a link to nothing creates what it names */
  n = readlink(path, to, sizeof(to) - 1);
  if (n <= 0 || (size_t) n >= sizeof(to) - 1) {
    c->hit = HTS_TRUE;
    return;
  }
  to[n] = '\0';
  if (to[0] != '/') {
    (void) control_split(path, &folder);
    StringCat(folder, to);
  } else {
    StringCopy(folder, to);
  }
  if (hts_same_file(c->path, StringBuff(folder)))
    c->hit = HTS_TRUE;
  StringFree(folder);
}

/* Does a link right inside the -O folders lead to the command file of opt, so
   that the crawl writes it when saving through the link? */
static hts_boolean control_link_target(const httrackp *opt) {
  control_link_check c = {.path = StringBuff(opt->control_file),
                          .hit = HTS_FALSE};

  hts_folder_links(StringBuff(opt->path_html), link_check, &c);
  hts_folder_links(StringBuff(opt->path_log), link_check, &c);
  return c.hit;
}
#endif

/* Is the command file of opt a file its crawl writes: the cookie jar, a debug
   file, or what a link right inside the -O folders leads to? */
static hts_boolean control_crawl_file(const httrackp *opt) {
  String folder = STRING_EMPTY;
  const char *const path = StringBuff(opt->control_file);
  hts_boolean is = control_engine_name(control_split(path, &folder)) ||
                   (StringNotEmpty(opt->cookies_file) &&
                    hts_same_file(path, StringBuff(opt->cookies_file)));

#ifndef _WIN32
  is = is || control_link_target(opt);
#endif
  StringFree(folder);
  return is;
}

hts_control_file_status hts_control_file_check(const httrackp *opt,
                                               hts_boolean start,
                                               hts_control_meta *made) {
  if (made != NULL)
    memset(made, 0, sizeof(*made));
  if (control_crawl_file(opt))
    return HTS_CONTROL_FILE_CRAWL_FILE;
  if (control_in_output(opt))
    return HTS_CONTROL_FILE_IN_OUTPUT;
  return hts_control_file_prepare(StringBuff(opt->control_file), start, made);
}

/* r just saw a file over HTS_CONTROL_FILE_MAX: TOO_BIG the first time. */
static hts_control_poll_result reader_too_big(hts_control_reader *r) {
  const hts_boolean newly = !r->too_big;

  r->too_big = HTS_TRUE;
  return newly ? HTS_CONTROL_POLL_TOO_BIG : HTS_CONTROL_POLL_OK;
}

/* Must r read the file m describes at now? */
static hts_boolean reader_due(const hts_control_reader *r,
                              const hts_control_meta *m, hts_mono now) {
  return !r->known || !r->settled || !meta_same(&r->meta, m) ||
         !hts_mono_before(now, r->next_read);
}

/* Read the file m describes from fd, and feed it unless r read the same bytes
   last time. */
static hts_boolean reader_read(hts_control_reader *r, int fd,
                               const hts_control_meta *m, hts_mono now,
                               hts_control_line_fn fn, void *arg) {
  char *buf = malloct((size_t) m->size + 1);
  uint64_t h1, h2;
  size_t n;

  if (buf == NULL || !control_read(fd, buf, (size_t) m->size, &n)) {
    freet(buf);
    r->known = HTS_FALSE;
    return HTS_FALSE;
  }
  r->reads++;
  r->known = HTS_TRUE;
  r->meta = *m;
  r->next_read = hts_mono_add_ms(now, CONTROL_REREAD_MS);
  r->settled = m->mtime + CONTROL_SETTLE_S < (LLint) time(NULL);
  /* 128 bits: an unchanged file skips every line */
  h1 = seen_key(r, hts_span_at(buf, n));
  {
    const uint64_t k2[2] = {r->key[1], r->key[0]};

    h2 = hts_control_siphash24(k2, hts_span_at(buf, n));
  }
  if (r->reads == 1 || h1 != r->hash1 || h2 != r->hash2) {
    r->hash1 = h1;
    r->hash2 = h2;
    r->feeds++;
    hts_control_reader_feed(r, hts_span_at(buf, n), fn, arg);
  }
  freet(buf);
  return HTS_TRUE;
}

hts_control_poll_result hts_control_reader_poll(hts_control_reader *r,
                                                const char *path, hts_mono now,
                                                hts_control_line_fn fn,
                                                void *arg) {
  hts_control_meta m;
  hts_control_poll_result result = HTS_CONTROL_POLL_OK;
  const int fd = control_open(path, HTS_FALSE, &m);

  if (fd == -1)
    return errno == ENOENT ? HTS_CONTROL_POLL_OK : HTS_CONTROL_POLL_FAILED;
  if (m.size > HTS_CONTROL_FILE_MAX) {
    result = reader_too_big(r);
  } else {
    r->too_big = HTS_FALSE;
    if (reader_due(r, &m, now) && !reader_read(r, fd, &m, now, fn, arg))
      result = HTS_CONTROL_POLL_FAILED;
  }
  control_close(fd);
  return result;
}

void hts_control_reader_free(hts_control_reader *r) {
  freet(r->seen);
  memset(r, 0, sizeof(*r));
}

/* A host name is at most this long, its NUL included. */
#define CONTROL_HOST_MAX 256

/* Port markers: any port, or 80 and 443 only. */
#define CONTROL_PORT_ANY (-1)
#define CONTROL_PORT_WEB 0

typedef struct control_host {
  char name[CONTROL_HOST_MAX]; /* lowercase, ASCII form */
  int port;
} control_host;

typedef TypedArray(control_host) control_hosts;

/* An address a start URL resolved to, as hts_addr_raw() gives it. */
typedef struct control_addr {
  unsigned char raw[16];
  size_t len;
} control_addr;

typedef TypedArray(control_addr) control_addrs;

/* Read the host of url, lowercase and in its ASCII form, into h. Its port is
   the one given, or with given_only CONTROL_PORT_ANY, else the scheme's. */
static hts_boolean control_host_of(const char *url, hts_boolean given_only,
                                   control_host *h) {
  hts_url_view v;
  hts_span host;
  LLint port;
  size_t i;
  hts_boolean ascii;

  if (!hts_url_view_parse(hts_span_of(url), &v))
    return HTS_FALSE;
  host = v.host;
  if (hts_span_last(host) == '.')
    host.len--;
  if (hts_span_empty(host) || hts_span_find_any(host, "@/\\ ") < host.len ||
      !hts_buf_put_span(HTS_BUF(h->name), host))
    return HTS_FALSE;
  for (i = 0, ascii = HTS_TRUE; h->name[i] != '\0'; i++) {
    h->name[i] = (char) hts_tolower((unsigned char) h->name[i]);
    ascii = ascii && (unsigned char) h->name[i] < 0x80;
  }
  if (!ascii && !hts_host_to_ascii(HTS_BUF(h->name), hts_span_of(h->name)))
    return HTS_FALSE;
  if (hts_span_present(v.port)) {
    if (!hts_span_parse_llint(v.port, 1, 65535, &port))
      return HTS_FALSE;
    h->port = (int) port;
  } else if (given_only) {
    h->port = CONTROL_PORT_ANY;
  } else if (hts_span_eq_ci(v.scheme, hts_span_of("https"))) {
    h->port = 443;
  } else if (hts_span_eq_ci(v.scheme, hts_span_of("ftp"))) {
    h->port = 21;
  } else {
    h->port = 80;
  }
  return HTS_TRUE;
}

/* Parse the --control-hosts list into out, if not NULL. HTS_FALSE with why
   in dst on a bad entry. */
static hts_boolean control_hosts_parse(const char *list, control_hosts *out,
                                       hts_buf dst) {
  hts_span rest = hts_span_of(list), item;

  while (hts_span_next_in(&rest, ',', &item)) {
    char entry[CONTROL_HOST_MAX + 8];
    control_host h;

    item = hts_span_trim(item, " \t", " \t");
    if (hts_span_empty(item))
      continue;
    if (!hts_buf_put_span(HTS_BUF(entry), item) ||
        hts_span_find_any(item, "/?#@") < item.len ||
        !control_host_of(entry, HTS_TRUE, &h)) {
      hts_buf_printf_clip(dst, "%.*s is not a host or host:port",
                          (int) hts_min_size(item.len, 64), item.p);
      return HTS_FALSE;
    }
    if (out != NULL && !TypedArrayPush(*out, h)) {
      hts_buf_printf_clip(dst, "out of memory");
      return HTS_FALSE;
    }
  }
  return HTS_TRUE;
}

hts_boolean hts_control_hosts_ok(const char *list, hts_buf dst) {
  return control_hosts_parse(list, NULL, dst);
}

/* Does port pass the port of envelope host h? */
static hts_boolean control_port_ok(const control_host *h, int port) {
  return h->port == CONTROL_PORT_ANY ||
         (h->port == CONTROL_PORT_WEB ? port == 80 || port == 443
                                      : h->port == port);
}

/* ------------------------------------------------------------ */
/* The channel                                                  */
/* ------------------------------------------------------------ */

typedef struct hts_control {
  httrackp *opt;
  hts_control_reader reader;
  hts_control_idle idle;
  hts_mono next_tick;
  hts_boolean started;      /* hts_control_start() accepted the file */
  hts_control_meta made;    /* made.created: this run made the file */
  hts_boolean events_was;   /* opt->events before --control set it */
  hts_boolean paused_by_us; /* the pause in force is ours */
  hts_boolean poll_failure_logged;
  int queued;
  int in_flight;
  control_hosts hosts;     /* the envelope's hosts */
  hts_boolean hosts_given; /* from --control-hosts, else start URLs */
  control_addrs start_addrs; /* the local addresses commands may reach */
  int adding;              /* hts_control_adding() depth */
  int clamped;             /* the adds among them from --control */
  int filters;             /* rules of setfilters, after the user's */
  struct control_pending *pending, **pending_end; /* add_url, setfilters */
  struct control_pending *waiting; /* add_url waiting for a robots.txt */
  size_t robots_seen;   /* robots_settled() when waiting was last tried */
  coucal fetched_urls;  /* the URLs counted in fetched */
  coucal queued_urls;   /* the URLs a queued breakpoint has seen */
  String deferred;      /* links met while paused: adr NUL fil NUL, in order */
  size_t deferred_at;   /* the first of them not tested yet */
  LLint fetched;        /* fetches ended, one per URL */
  hts_boolean stepping; /* a step runs */
  String step_id;       /* id of the last step */
  LLint step_files, step_bytes, step_seconds; /* its budgets, 0 for none */
  LLint step_fetched0, step_bytes0;           /* the counters at its start */
  hts_mono step_start;

  /* the engine wrote a paused event, and its idle event is not written yet */
  struct {
    hts_boolean due;
    control_pause_cause cause;
  } idle_line;

  /* paused events held until that idle event: a challenge, then breakpoints */
  struct {
    String challenge; /* its url, or empty */
    String fields;    /* the fields of the first breakpoint, or empty */
    String also;      /* the names of the others, joined by ',' */
  } held;

  hts_breakpoint breaks[HTS_CONTROL_BREAKPOINTS_MAX];
  int nbreaks;
} hts_control;

/* An add_url or a setfilters waiting for hts_control_apply(). */
typedef struct control_pending {
  struct control_pending *next;
  hts_control_verb verb;
  String id;
  String cmd;
  char **list; /* the URLs or rules */
  hts_add_result *results; /* of each URL, while it waits for a robots.txt */
} control_pending;

/* The started channel of opt, or NULL. */
static hts_control *control_of(const httrackp *opt) {
  hts_control *const st = (hts_control *) opt->control_state;

  return st != NULL && st->started ? st : NULL;
}

/* Add the host of the start URL adr to the envelope of st. */
static void control_add_start_host(httrackp *opt, hts_control *st,
                                   const char *adr) {
  control_host h;
  size_t i;

  if (!control_host_of(adr, HTS_FALSE, &h))
    return;
  if (h.port == 80 || h.port == 443)
    h.port = CONTROL_PORT_WEB;
  for (i = 0; i < TypedArraySize(st->hosts); i++) {
    const control_host *const e = &TypedArrayNth(st->hosts, i);

    if (strcmp(e->name, h.name) == 0 && e->port == h.port)
      return;
  }
  if (!TypedArrayPush(st->hosts, h))
    hts_log_print(opt, LOG_WARNING, "control: no memory to keep the host %s",
                  h.name);
}

/* Keep each local address the host of the start URL url resolves to. It runs
   once before any fetch, so a later DNS answer cannot add one. */
static void control_add_start_addrs(httrackp *opt, hts_control *st,
                                    const char *url) {
  control_host h;
  hts_dns_result dns;
  lien_adrfil af;
  int i;

  /* the engine connects to the --host-alias target, so resolve that */
  if (ident_url_absolute(url, &af) < 0 ||
      !control_host_of(hts_host_alias_fold(opt, &af), HTS_FALSE, &h) ||
      hts_dns_resolve(opt, h.name, opt->timeout, &opt->state.stop, &dns) !=
          HTS_DNS_OK)
    return;
  for (i = 0; i < dns.count; i++) {
    const hts_span raw = hts_addr_raw(&dns.addr[i]);
    control_addr e;

    if (!hts_addr_is_local(raw))
      continue;
    memcpy(e.raw, raw.p, raw.len);
    e.len = raw.len;
    if (!TypedArrayPush(st->start_addrs, e))
      hts_log_print(opt, LOG_WARNING,
                    "control: no memory to keep an address of %s", h.name);
  }
}

hts_boolean hts_control_addr_ok(const httrackp *opt, const SOCaddr *addr) {
  const hts_control *const st = control_of(opt);
  const hts_span raw = hts_addr_raw(addr);
  size_t i;

  if (st == NULL || (raw.len != 0 && !hts_addr_is_local(raw)))
    return HTS_TRUE;
  for (i = 0; i < TypedArraySize(st->start_addrs); i++) {
    const control_addr *const e = &TypedArrayNth(st->start_addrs, i);

    if (raw.len != 0 && e->len == raw.len &&
        memcmp(e->raw, raw.p, raw.len) == 0)
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Does the host of adr pass the envelope's host test? */
static hts_boolean envelope_host(httrackp *opt, const hts_control *st,
                                 hts_link_origin origin, const char *adr) {
  const int travel = opt->travel & HTS_TRAVEL_SCOPE_MASK;
  control_host h;
  size_t i;

  if (!control_host_of(adr, HTS_FALSE, &h))
    return HTS_FALSE;
  /* a start URL and its redirects define the envelope */
  if (origin == HTS_ORIGIN_START && !st->hosts_given)
    return HTS_TRUE;
  if (!st->hosts_given && travel == HTS_TRAVEL_EVERYWHERE)
    return HTS_TRUE;
  for (i = 0; i < TypedArraySize(st->hosts); i++) {
    const control_host *const e = &TypedArrayNth(st->hosts, i);

    if (!control_port_ok(e, h.port))
      continue;
    if (strcmp(e->name, h.name) == 0)
      return HTS_TRUE;
    if (st->hosts_given)
      continue;
    if ((travel == HTS_TRAVEL_SAME_DOMAIN &&
         hts_travel_same_domain(e->name, h.name) == 1) ||
        (travel == HTS_TRAVEL_SAME_TLD &&
         hts_travel_same_tld(e->name, h.name) == 1) ||
        hts_host_same_alias(hts_host_alias_rules(opt), e->name, h.name,
                            hts_host_alias_collapse_www(opt)))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

hts_envelope hts_control_envelope(httrackp *opt, hts_link_origin origin,
                                  const char *adr, const char *fil) {
  const hts_control *const st = control_of(opt);
  int verdict;

  if (st == NULL)
    return HTS_ENVELOPE_IN;
  if (!envelope_host(opt, st, origin, adr))
    return HTS_ENVELOPE_HOST;
  if (origin == HTS_ORIGIN_START)
    return HTS_ENVELOPE_IN;
  verdict = filters_match_url(*opt->filters.filters,
                              hts_control_rules_below(opt), adr, fil, NULL);
  if (verdict == -1)
    return HTS_ENVELOPE_RULE;
  if (hts_robots_forbids(opt, adr, fil, verdict != 0, HTS_FALSE))
    return HTS_ENVELOPE_ROBOTS;
  return HTS_ENVELOPE_IN;
}

int hts_control_rules_below(const httrackp *opt) {
  /* the launch and front end rules come first */
  return control_of(opt) == NULL
             ? -1
             : hts_min_int(opt->wizard_filters + opt->user_filters,
                           *opt->filters.filptr);
}

hts_link_origin hts_control_origin(const httrackp *opt, int ptr) {
  const hts_control *const st = (const hts_control *) opt->control_state;

  return ptr == 0 && (st == NULL || st->adding == 0) ? HTS_ORIGIN_START
                                                     : HTS_ORIGIN_LINK;
}

void hts_control_adding(httrackp *opt, hts_boolean on, hts_boolean clamp) {
  hts_control *const st = (hts_control *) opt->control_state;
  const int step = on ? 1 : -1;

  if (st == NULL)
    return;
  st->adding += step;
  if (clamp)
    st->clamped += step;
}

const char *hts_control_refusing_rule(const httrackp *opt, const char *adr,
                                      const char *fil) {
  const int below = hts_control_rules_below(opt);
  int depth = -1;

  /* a rule below the layer is the user's, which the engine already applied */
  if (below < 0 ||
      filters_match_url(*opt->filters.filters, *opt->filters.filptr, adr, fil,
                        &depth) != -1 ||
      depth < below)
    return NULL;
  return (*opt->filters.filters)[depth];
}

hts_boolean hts_control_awaits_robots(const httrackp *opt) {
  const hts_control *const st = control_of(opt);

  return st != NULL && st->waiting != NULL;
}

hts_boolean hts_control_in_add(const httrackp *opt) {
  const hts_control *const st = control_of(opt);

  return st != NULL && st->clamped > 0;
}

hts_boolean hts_control_robots_unread(httrackp *opt, const char *adr) {
  return hts_control_in_add(opt) && opt->robots && opt->robotsptr != NULL &&
         !robots_loaded((const robots_wizard *) opt->robotsptr, adr);
}

void hts_control_start_host(httrackp *opt, const char *adr) {
  hts_control *const st = control_of(opt);

  if (st != NULL && !st->hosts_given)
    control_add_start_host(opt, st, adr);
}

/* The name of r in an applied event. */
static const char *add_result_name(hts_add_result r) {
  return (unsigned) r < HTS_ADD_RESULT_COUNT ? add_result_names[r] : "unknown";
}

/* Queue req, whose list it takes, for hts_control_apply(). */
static hts_boolean control_queue(hts_control *st, hts_control_request *req) {
  control_pending *const p = calloct(1, sizeof(*p));

  if (p == NULL)
    return HTS_FALSE;
  p->verb = req->verb;
  StringCopy(p->id, StringBuff(req->id));
  StringCopy(p->cmd, StringBuff(req->cmd));
  p->list = req->list;
  req->list = NULL;
  *st->pending_end = p;
  st->pending_end = &p->next;
  return HTS_TRUE;
}

/* Write the applied event of p, whose result is the JSON value result. */
static void control_applied(hts_control *st, const control_pending *p,
                            const String *result) {
  String fields = STRING_EMPTY;

  StringCat(fields, ",\"id\":");
  StringCat(fields, StringBuff(p->id));
  hts_json_field_string(&fields, "cmd", StringBuff(p->cmd));
  StringCat(fields, ",\"result\":");
  StringMemcat(fields, StringBuff(*result), StringLength(*result));
  hts_events_line(st->opt, "applied", &fields);
  StringFree(fields);
}

/* Write the applied event of an add_url p, each URL having result r[i]. */
static void control_applied_urls(hts_control *st, const control_pending *p,
                                 const hts_add_result *r) {
  String result = STRING_EMPTY;
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  size_t i;

  StringAddchar(result, '[');
  for (i = 0; p->list[i] != NULL; i++) {
    StringCat(result, i != 0 ? ",{" : "{");
    StringCat(result, "\"url\":");
    hts_json_string(&result, url_nologin_r(HTS_BUF(url), p->list[i]));
    hts_json_field_string(&result, "status", add_result_name(r[i]));
    StringAddchar(result, '}');
  }
  StringAddchar(result, ']');
  control_applied(st, p, &result);
  StringFree(result);
}

/* Unlink the first pending command, and return it. */
static control_pending *control_pending_unlink(hts_control *st) {
  control_pending *const p = st->pending;

  st->pending = p->next;
  if (st->pending == NULL)
    st->pending_end = &st->pending;
  return p;
}

static void control_pending_free(control_pending *p) {
  StringFree(p->id);
  StringFree(p->cmd);
  hts_addurl_free(p->list);
  freet(p->results);
  freet(p);
}

/* Write the applied event of an add_url p, or keep it waiting while one of its
   URLs waits for a robots.txt. */
static void control_add_settle(hts_control *st, control_pending *p) {
  size_t i;

  for (i = 0; p->list[i] != NULL; i++) {
    if (p->results[i] == HTS_ADD_ROBOTS_QUEUED) {
      control_pending **end = &st->waiting;

      while (*end != NULL)
        end = &(*end)->next;
      p->next = NULL;
      *end = p;
      return;
    }
  }
  control_applied_urls(st, p, p->results);
  control_pending_free(p);
}

/* Try the waiting URLs again once a robots.txt answered since the last try. */
static void control_retry_waiting(httrackp *opt, hts_control *st,
                                  hts_control_add_fn add, void *arg) {
  control_pending *list;
  size_t settled;

  if (st->waiting == NULL || opt->robotsptr == NULL)
    return;
  settled = robots_settled((const robots_wizard *) opt->robotsptr);
  if (settled == st->robots_seen)
    return;
  st->robots_seen = settled;
  list = st->waiting;
  st->waiting = NULL;
  while (list != NULL) {
    control_pending *const p = list;
    size_t i;

    list = p->next;
    for (i = 0; p->list[i] != NULL; i++)
      if (p->results[i] == HTS_ADD_ROBOTS_QUEUED && !hts_run_is_ending(opt))
        p->results[i] = add(arg, p->list[i]);
    control_add_settle(st, p);
  }
}

/* Unlink and free the first pending command. */
static void control_pending_pop(hts_control *st) {
  control_pending_free(control_pending_unlink(st));
}

/* ------------------------------------------------------------ */
/* step and breakpoints                                         */
/* ------------------------------------------------------------ */

/* Append the run's fetched and bytes counters to fields. */
static void counters_fields(const hts_control *st, String *fields) {
  hts_json_field_number(fields, "fetched", st->fetched);
  hts_json_field_number(fields, "bytes", hts_stat_recv_get());
}

/* Append "step":{...}: the id of the last step and what it counted. */
static void step_fields(const hts_control *st, String *fields) {
  StringCat(*fields, ",\"step\":{\"id\":");
  StringCat(*fields, StringBuff(st->step_id));
  hts_json_field_number(fields, "files", st->fetched - st->step_fetched0);
  hts_json_field_number(fields, "bytes", hts_stat_recv_get() - st->step_bytes0);
  StringAddchar(*fields, '}');
}

/* Pause the crawl for cause, and write a paused event with the fields extra.
   An idle event follows once no transfer is left. */
static void control_paused(hts_control *st, control_pause_cause cause,
                           const String *extra) {
  String fields = STRING_EMPTY;

  hts_setpause(st->opt, 1);
  st->paused_by_us = HTS_TRUE;
  st->stepping = HTS_FALSE;
  st->idle_line.due = HTS_TRUE;
  st->idle_line.cause = cause;
  hts_json_field_string(&fields, "cause", pause_cause_names[cause]);
  StringMemcat(fields, StringBuff(*extra), StringLength(*extra));
  counters_fields(st, &fields);
  hts_events_line(st->opt, "paused", &fields);
  StringFree(fields);
}

/* Write the idle event the last paused event waits for. */
static void control_idle(hts_control *st) {
  String fields = STRING_EMPTY;

  st->idle_line.due = HTS_FALSE;
  hts_json_field_string(&fields, "cause",
                        pause_cause_names[st->idle_line.cause]);
  if (st->idle_line.cause == CONTROL_PAUSE_STEP)
    step_fields(st, &fields);
  counters_fields(st, &fields);
  hts_events_line(st->opt, "idle", &fields);
  StringFree(fields);
}

/* Pause when the running step met one of its budgets. */
static void control_step_check(hts_control *st, hts_mono now) {
  String extra = STRING_EMPTY;

  if (!st->stepping || hts_run_is_ending(st->opt))
    return;
  if (!((st->step_files != 0 &&
         st->fetched - st->step_fetched0 >= st->step_files) ||
        (st->step_bytes != 0 &&
         hts_stat_recv_get() - st->step_bytes0 >= st->step_bytes) ||
        (st->step_seconds != 0 &&
         hts_timeout_elapsed(st->step_start, now, (int) st->step_seconds))))
    return;
  StringCat(extra, ",\"id\":");
  StringCat(extra, StringBuff(st->step_id));
  step_fields(st, &extra);
  control_paused(st, CONTROL_PAUSE_STEP, &extra);
  StringFree(extra);
}

/* Remove breakpoint i of st. */
static void control_break_remove(hts_control *st, int i) {
  breakpoint_free(&st->breaks[i]);
  memmove(&st->breaks[i], &st->breaks[i + 1],
          (size_t) (st->nbreaks - i - 1) * sizeof(st->breaks[0]));
  st->nbreaks--;
  memset(&st->breaks[st->nbreaks], 0, sizeof(st->breaks[0]));
}

/* Append the fields of a paused event for b, which ev fired. */
static void break_fields(const hts_breakpoint *b, const hts_break_event *ev,
                         String *extra) {
  char BIGSTK buf[HTS_URLMAXSIZE * 2];
  const char *url = buf;

  if (ev->adr != NULL)
    hts_link_url_nologin(ev->adr, ev->fil, HTS_BUF(buf));
  else
    url = url_nologin_r(HTS_BUF(buf), ev->text);
  hts_json_field_string(extra, "name", StringBuff(b->name));
  hts_json_field_string(extra, "on", break_on_names[b->on]);
  hts_json_field_string(extra, "url", url);
  if (b->on == HTS_BREAK_FETCHED)
    hts_json_field_number(extra, "status", ev->status);
  if (b->on == HTS_BREAK_REFUSED)
    hts_json_field_string(extra, "reason", hts_refusal_name(ev->reason));
  hts_json_field_number(extra, "hits", b->hits);
}

/* Write one held paused event, unless an idle event is still due: the
   challenge first, then the breakpoints. HTS_TRUE if one was written. */
static hts_boolean control_release_one(hts_control *st) {
  String extra = STRING_EMPTY;
  hts_boolean written = HTS_TRUE;

  if (st->idle_line.due) {
    written = HTS_FALSE;
  } else if (StringNotEmpty(st->held.challenge)) {
    hts_json_field_string(&extra, "url", StringBuff(st->held.challenge));
    StringClear(st->held.challenge);
    control_paused(st, CONTROL_PAUSE_CHALLENGE, &extra);
  } else if (StringNotEmpty(st->held.fields)) {
    StringMemcat(extra, StringBuff(st->held.fields),
                 StringLength(st->held.fields));
    if (StringNotEmpty(st->held.also)) {
      StringCat(extra, ",\"also\":[");
      StringMemcat(extra, StringBuff(st->held.also),
                   StringLength(st->held.also));
      StringAddchar(extra, ']');
    }
    StringClear(st->held.fields);
    StringClear(st->held.also);
    control_paused(st, CONTROL_PAUSE_BREAKPOINT, &extra);
  } else {
    written = HTS_FALSE;
  }
  StringFree(extra);
  return written;
}

/* control_release_one, but once the run ends hts_control_drain() writes them,
   after the transfers. */
static void control_release(hts_control *st) {
  if (!hts_run_is_ending(st->opt))
    (void) !control_release_one(st); /* nothing held is a no-op */
}

/* Test ev against every breakpoint, and fire those at their count. They join
   one paused event, written once no idle event is due. */
static void control_break(hts_control *st, const hts_break_event *ev) {
  int i = 0;

  if (hts_run_is_ending(st->opt))
    return;
  while (i < st->nbreaks) {
    hts_breakpoint *const b = &st->breaks[i];

    if (!hts_breakpoint_hit(b, ev)) {
      i++;
      continue;
    }
    if (!StringNotEmpty(st->held.fields)) {
      break_fields(b, ev, &st->held.fields);
    } else {
      if (StringNotEmpty(st->held.also))
        StringAddchar(st->held.also, ',');
      hts_json_string(&st->held.also, StringBuff(b->name));
    }
    control_break_remove(st, i);
  }
  control_release(st);
}

/* The index of the breakpoint named name, or -1. */
static int control_break_find(const hts_control *st, const char *name) {
  int i;

  for (i = 0; i < st->nbreaks; i++)
    if (strcmp(StringBuff(st->breaks[i].name), name) == 0)
      return i;
  return -1;
}

void hts_control_fetched(httrackp *opt, const char *adr, const char *fil,
                         int status, const char *mime) {
  hts_control *const st = control_of(opt);
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  const hts_break_event ev = {.on = HTS_BREAK_FETCHED,
                              .adr = adr,
                              .fil = fil,
                              .status = status,
                              .mime = mime};

  /* robots.txt is not counted: it has no manifest line */
  if (st == NULL || adr[0] == '\0' || fil[0] == '\0' ||
      strcmp(fil, "/robots.txt") == 0)
    return;
  /* a step counts a URL once, so a retry spends no budget */
  hts_link_url_nologin(adr, fil, HTS_BUF(url));
  if (!coucal_exists(st->fetched_urls, url)) {
    coucal_write(st->fetched_urls, url, 0);
    st->fetched++;
  }
  control_break(st, &ev);
  control_step_check(st, hts_mono_now());
}

/* Test the links met during a pause, until one pauses the crawl again. */
static void control_queued_flush(hts_control *st) {
  httrackp *const opt = st->opt;

  while (st->deferred_at < StringLength(st->deferred) &&
         !opt->state._hts_setpause && !hts_run_is_ending(opt)) {
    const char *const adr = StringBuff(st->deferred) + st->deferred_at;
    const char *const fil = adr + strlen(adr) + 1;
    const hts_break_event ev = {.on = HTS_BREAK_QUEUED, .adr = adr, .fil = fil};

    st->deferred_at =
        (size_t) (fil + strlen(fil) + 1 - StringBuff(st->deferred));
    /* a rule set during the pause refuses it before any request */
    if (hts_control_refusing_rule(opt, adr, fil) == NULL)
      control_break(st, &ev);
  }
  if (st->deferred_at == StringLength(st->deferred) || hts_run_is_ending(opt)) {
    StringClear(st->deferred);
    st->deferred_at = 0;
  }
}

void hts_control_queued(httrackp *opt, const char *adr, const char *fil) {
  hts_control *const st = control_of(opt);
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  const hts_break_event ev = {.on = HTS_BREAK_QUEUED, .adr = adr, .fil = fil};

  if (st == NULL || adr[0] == '\0' || strcmp(fil, "/robots.txt") == 0)
    return;
  control_queued_flush(st);
  /* a probed link is recorded after its probe */
  hts_link_url_nologin(adr, fil, HTS_BUF(url));
  if (coucal_exists(st->queued_urls, url))
    return;
  coucal_write(st->queued_urls, url, 0);
  /* no request leaves during a pause, so test it against the breakpoints set
     by its end */
  if (opt->state._hts_setpause) {
    StringMemcat(st->deferred, adr, strlen(adr) + 1);
    StringMemcat(st->deferred, fil, strlen(fil) + 1);
  } else {
    control_break(st, &ev);
  }
}

void hts_control_refused(httrackp *opt, const char *adr, const char *fil,
                         const char *text, hts_refusal why) {
  hts_control *const st = control_of(opt);
  const hts_break_event ev = {.on = HTS_BREAK_REFUSED,
                              .adr = adr,
                              .fil = fil,
                              .text = text,
                              .reason = why};

  if (st != NULL)
    control_break(st, &ev);
}

void hts_control_challenge(httrackp *opt, const char *url) {
  hts_control *const st = control_of(opt);

  /* a second challenge is fetched again on resume, and challenges again */
  if (st == NULL || hts_run_is_ending(opt) ||
      StringNotEmpty(st->held.challenge))
    return;
  StringCopy(st->held.challenge, url);
  control_release(st);
}

/* Append the budgets of req to result as {"step":{...}}. */
static void step_budgets(const hts_control_request *req, String *result) {
  static const char *const names[] = {"files", "bytes", "seconds"};
  const LLint budgets[] = {req->files, req->bytes, req->seconds};
  const char *sep = "";
  char field[64];
  size_t i;

  StringCat(*result, "{\"step\":{");
  for (i = 0; i < sizeof(budgets) / sizeof(budgets[0]); i++) {
    if (budgets[i] != 0) {
      snprintf(field, sizeof(field), "%s\"%s\":" LLintP, sep, names[i],
               budgets[i]);
      StringCat(*result, field);
      sep = ",";
    }
  }
  StringCat(*result, "}}");
}

/* Start the step req: clear the pause and count from now. */
static void control_step(hts_control *st, const hts_control_request *req) {
  StringCopy(st->step_id, StringBuff(req->id));
  st->step_files = req->files;
  st->step_bytes = req->bytes;
  st->step_seconds = req->seconds;
  st->step_fetched0 = st->fetched;
  st->step_bytes0 = hts_stat_recv_get();
  st->step_start = hts_mono_now();
  st->stepping = HTS_TRUE;
  st->idle_line.due = HTS_FALSE;
  hts_setpause(st->opt, 0);
  st->paused_by_us = HTS_FALSE;
}

/* Set the breakpoint of req, which it takes, replacing one of its name. */
static void control_break_set(hts_control *st, hts_control_request *req,
                              String *result) {
  int i = control_break_find(st, StringBuff(req->brk.name));

  if (i >= 0)
    breakpoint_free(&st->breaks[i]);
  else
    i = st->nbreaks++;
  st->breaks[i] = req->brk;
  memset(&req->brk, 0, sizeof(req->brk));
  StringCat(*result, "{\"name\":");
  hts_json_string(result, StringBuff(st->breaks[i].name));
  hts_json_field_number(result, "breakpoints", st->nbreaks);
  StringAddchar(*result, '}');
}

/* Clear the breakpoint req names, or all of them. */
static void control_break_clear(hts_control *st, const hts_control_request *req,
                                String *result) {
  int cleared = 0;
  int i;

  if (req->all) {
    while (st->nbreaks != 0) {
      control_break_remove(st, 0);
      cleared++;
    }
  } else if ((i = control_break_find(st, StringBuff(req->brk.name))) >= 0) {
    control_break_remove(st, i);
    cleared = 1;
  }
  StringCatPrintf(*result, "{\"cleared\":%d}", cleared);
}

void hts_control_apply(httrackp *opt, struct_back *sback, int ptr,
                       hts_control_add_fn add, void *arg) {
  hts_control *const st = control_of(opt);

  if (st != NULL && add != NULL && !hts_control_in_add(opt) &&
      !hts_run_is_ending(opt))
    control_retry_waiting(opt, st, add, arg);
  /* a stop can land inside an add's probe, so check before each command */
  while (st != NULL && st->pending != NULL && !hts_run_is_ending(opt)) {
    control_pending *const p = st->pending;
    String result = STRING_EMPTY;

    /* inside an add, the commands behind it run only while a pause holds it */
    if (hts_control_in_add(opt) && !opt->state._hts_setpause)
      break;

    if (p->verb == HTS_CONTROL_ADD_URL) {
      size_t n = 0, i;

      /* adds never nest */
      if (add == NULL || hts_control_in_add(opt))
        break;
      while (p->list[n] != NULL)
        n++;
      if ((p->results = calloct(n, sizeof(*p->results))) == NULL)
        break; /* tried again at the next call */
      /* a pause in its probe applies the commands behind it */
      (void) control_pending_unlink(st);
      for (i = 0; i < n; i++)
        p->results[i] =
            hts_run_is_ending(opt) ? HTS_ADD_NOT_APPLIED : add(arg, p->list[i]);
      control_add_settle(st, p);
    } else {
      const int first = opt->wizard_filters + opt->user_filters;
      const hts_live_counts counts =
          hts_set_control_filters(opt, sback, ptr, &st->filters, p->list);
      int i;

      p->list = NULL; /* taken */
      hts_log_print(opt, LOG_NOTICE,
                    "control: %d scan rule(s) set, %d queued link(s) dropped",
                    counts.set, counts.dropped);
      StringCatPrintf(result, "{\"dropped\":%d,\"rules\":[", counts.dropped);
      for (i = 0; i < st->filters; i++) {
        if (i != 0)
          StringAddchar(result, ',');
        hts_json_string(&result, (*opt->filters.filters)[first + i]);
      }
      StringCat(result, "]}");
      control_applied(st, p, &result);
      control_pending_pop(st);
    }
    StringFree(result);
  }
}

void hts_apply_user_changes(httrackp *opt, struct_back *sback, int ptr,
                            hts_control_add_fn add, void *arg) {
  /* the control layer sits after the front end's rules */
  hts_apply_live_filters(opt, sback, ptr);
  hts_control_apply(opt, sback, ptr, add, arg);
}

void hts_control_drain(httrackp *opt) {
  hts_control *const st = control_of(opt);

  /* no transfer is left once the run ends, so each paused line held gets its
     idle line */
  if (st != NULL && st->idle_line.due && !opt->state._hts_setpause)
    st->idle_line.due = HTS_FALSE;
  while (st != NULL) {
    if (st->idle_line.due)
      control_idle(st);
    else if (!control_release_one(st))
      break;
  }
  /* the run ended before their robots.txt answered: robots_pending */
  while (st != NULL && st->waiting != NULL) {
    control_pending *const p = st->waiting;

    st->waiting = p->next;
    control_applied_urls(st, p, p->results);
    control_pending_free(p);
  }
  while (st != NULL && st->pending != NULL) {
    String result = STRING_EMPTY;

    StringCat(result, "{\"status\":");
    hts_json_string(&result, add_result_name(HTS_ADD_NOT_APPLIED));
    StringAddchar(result, '}');
    control_applied(st, st->pending, &result);
    StringFree(result);
    control_pending_pop(st);
  }
}

/* The '+' rules of list that a host wildcard lets reach any host, as a JSON
   array, or empty. */
static void control_wide_rules(char **list, String *out) {
  size_t i;

  for (i = 0; list[i] != NULL; i++) {
    const hts_span pattern = hts_span_of(list[i] + 1);
    const hts_span host = hts_span_at(pattern.p, hts_span_find(pattern, '/'));

    if (list[i][0] != '+' || hts_span_find_any(host, "*?[") >= host.len)
      continue;
    StringCat(*out, StringLength(*out) == 0 ? "[" : ",");
    hts_json_string(out, list[i]);
  }
  if (StringLength(*out) != 0)
    StringAddchar(*out, ']');
}

void hts_control_idle_command(hts_control_idle *c, hts_mono now) {
  c->since = now;
}

hts_boolean hts_control_idle_tick(hts_control_idle *c, hts_boolean paused,
                                  hts_mono now, int seconds) {
  if (paused && !c->paused)
    c->since = now;
  c->paused = paused;
  return paused && seconds > 0 && hts_timeout_elapsed(c->since, now, seconds);
}

/* Append the counters of a status reply to result. */
static void status_result(const hts_control *st, String *result) {
  const httrackp *const opt = st->opt;
  const LLint bytes = hts_stat_recv_get();
  const LLint elapsed = (LLint) (hts_mirror_elapsed_ms() / 1000);
  const int links = opt->lien_tot;
  int i;

  StringCat(*result, "{\"paused\":");
  StringCat(*result, opt->state._hts_setpause ? "true" : "false");
  hts_json_field_number(result, "files", HTS_STAT.stat_files);
  hts_json_field_number(result, "bytes", bytes);
  hts_json_field_number(result, "queued", st->queued);
  hts_json_field_number(result, "in_flight", st->in_flight);
  hts_json_field_number(result, "elapsed_s", elapsed);
  if (opt->maxsite > 0) {
    hts_json_field_number(result, "max_bytes", opt->maxsite);
    hts_json_field_number(result, "bytes_left",
                          hts_max_i64(0, opt->maxsite - bytes));
  }
  if (opt->maxtime > 0) {
    hts_json_field_number(result, "max_seconds", opt->maxtime);
    hts_json_field_number(result, "seconds_left",
                          hts_max_i64(0, opt->maxtime - elapsed));
  }
  if (opt->maxlink > 0) {
    hts_json_field_number(result, "max_links", opt->maxlink);
    hts_json_field_number(result, "links_left",
                          hts_max_i64(0, (LLint) opt->maxlink - links));
  }
  hts_json_field_number(result, "fetched", st->fetched);
  if (st->stepping)
    step_fields(st, result);
  StringCat(*result, ",\"breakpoints\":[");
  for (i = 0; i < st->nbreaks; i++) {
    if (i != 0)
      StringAddchar(*result, ',');
    hts_json_string(result, StringBuff(st->breaks[i].name));
  }
  StringCat(*result, "]}");
}

/* Run req and append its reply fields to fields. */
static void control_run(hts_control *st, hts_control_request *req,
                        String *fields) {
  httrackp *const opt = st->opt;
  String result = STRING_EMPTY;

  if (req->error == HTS_CONTROL_OK && req->verb != HTS_CONTROL_STOP &&
      req->verb != HTS_CONTROL_STATUS && hts_run_is_ending(opt))
    request_fail(req, HTS_CONTROL_ENDING, "the run is stopping", NULL);
  if (req->error == HTS_CONTROL_OK && req->verb == HTS_CONTROL_BREAKPOINT &&
      st->nbreaks == HTS_CONTROL_BREAKPOINTS_MAX &&
      control_break_find(st, StringBuff(req->brk.name)) < 0)
    request_fail(req, HTS_CONTROL_LIMIT,
                 "at most " CONTROL_STR(
                     HTS_CONTROL_BREAKPOINTS_MAX) " breakpoints are set",
                 NULL);
  if (req->error == HTS_CONTROL_OK && (req->verb == HTS_CONTROL_ADD_URL ||
                                       req->verb == HTS_CONTROL_SETFILTERS)) {
    String wide = STRING_EMPTY;
    const int count = (int) req->count;

    if (req->verb == HTS_CONTROL_SETFILTERS)
      control_wide_rules(req->list, &wide);
    if (control_queue(st, req)) {
      StringCatPrintf(result, "{\"queued\":%d", count);
      /* the envelope, not the rule, bounds these */
      if (StringLength(wide) != 0) {
        StringCat(result, ",\"wide\":");
        StringMemcat(result, StringBuff(wide), StringLength(wide));
      }
      StringAddchar(result, '}');
    } else {
      request_fail(req, HTS_CONTROL_NO_MEMORY, "out of memory", NULL);
    }
    StringFree(wide);
  }
  if (req->error != HTS_CONTROL_OK) {
    hts_control_reply_error(req, fields);
    StringFree(result);
    return;
  }
  switch (req->verb) {
  case HTS_CONTROL_PAUSE:
    hts_setpause(opt, 1);
    st->paused_by_us = HTS_TRUE;
    st->stepping = HTS_FALSE;
    StringCat(result, "{\"paused\":true}");
    break;
  case HTS_CONTROL_RESUME:
    hts_setpause(opt, 0);
    st->paused_by_us = HTS_FALSE;
    st->stepping = HTS_FALSE;
    st->idle_line.due = HTS_FALSE;
    StringCat(result, "{\"paused\":false}");
    break;
  case HTS_CONTROL_STEP:
    control_step(st, req);
    step_budgets(req, &result);
    break;
  case HTS_CONTROL_BREAKPOINT:
    control_break_set(st, req, &result);
    break;
  case HTS_CONTROL_CLEAR_BREAKPOINT:
    control_break_clear(st, req, &result);
    break;
  case HTS_CONTROL_STOP:
    hts_request_stop(opt, req->keep_resume);
    StringCat(result, "{\"stopping\":");
    StringCat(result, req->keep_resume ? "\"now\""
                      : hts_load_acquire_int(&opt->state.stop) >= HTS_STOP_CUT
                          ? "\"cut\""
                          : "\"finish\"");
    StringCat(result, "}");
    break;
  case HTS_CONTROL_STATUS:
    status_result(st, &result);
    break;
  case HTS_CONTROL_ADD_URL:
  case HTS_CONTROL_SETFILTERS:
    break; /* queued above */
  }
  reply_head(req, fields);
  StringCat(*fields, ",\"ok\":true,\"result\":");
  StringMemcat(*fields, StringBuff(result), StringLength(result));
  StringFree(result);
}

/* hts_control_line_fn: run a new command line and write its reply. */
static void control_line(void *arg, hts_span line, hts_control_request *req) {
  hts_control *const st = (hts_control *) arg;
  String fields = STRING_EMPTY;

  (void) line;
  hts_control_idle_command(&st->idle, hts_mono_now());
  control_run(st, req, &fields);
  hts_events_line(st->opt, "reply", &fields);
  StringFree(fields);
}

hts_control_file_status hts_control_prepare(httrackp *opt) {
  hts_control *st;
  hts_control_file_status status;

  hts_control_end(opt);
  if (StringLength(opt->control_file) == 0)
    return HTS_CONTROL_FILE_OK;
  if ((st = calloct(1, sizeof(*st))) == NULL)
    return HTS_CONTROL_FILE_UNUSABLE;
  status = hts_control_file_check(opt, HTS_TRUE, &st->made);
  if (status == HTS_CONTROL_FILE_OK) {
    st->opt = opt;
    opt->control_state = st;
  } else {
    freet(st);
  }
  return status;
}

hts_boolean hts_control_start(httrackp *opt, const char *starts) {
  const char *const path = StringBuff(opt->control_file);
  const hts_control *const prepared = (hts_control *) opt->control_state;
  hts_control *st;
  hts_control_file_status status;
  String fields = STRING_EMPTY;
  char why[256];

  if (StringLength(opt->control_file) == 0)
    return HTS_TRUE;
  /* hts_control_prepare() empties it once, so that no command left from an
     earlier run acts on this one, and a sandbox may then forbid writing */
  status = prepared != NULL && !prepared->started
               ? hts_control_file_check(opt, HTS_FALSE, NULL)
               : hts_control_prepare(opt);
  if (status != HTS_CONTROL_FILE_OK) {
    hts_log_print(opt, LOG_ERROR, "control: %s %s", path,
                  hts_control_file_why(status));
    hts_control_end(opt);
    return HTS_FALSE;
  }
  st = (hts_control *) opt->control_state;
  st->pending_end = &st->pending;
  if ((st->fetched_urls = coucal_new(0)) == NULL ||
      (st->queued_urls = coucal_new(0)) == NULL) {
    hts_log_print(opt, LOG_ERROR, "control: out of memory");
    hts_control_end(opt);
    return HTS_FALSE;
  }
  coucal_set_name(st->fetched_urls, "control_fetched");
  coucal_set_name(st->queued_urls, "control_queued");
  st->hosts_given = StringNotEmpty(opt->control_hosts);
  if (!control_hosts_parse(StringBuff(opt->control_hosts), &st->hosts,
                           HTS_BUF(why))) {
    hts_log_print(opt, LOG_ERROR, "control: --control-hosts: %s", why);
    hts_control_end(opt);
    return HTS_FALSE;
  }
  /* fixed before any command can apply, so that no add_url widens it */
  if (starts != NULL) {
    hts_span rest = hts_span_of(starts), line;

    while (hts_span_next_in(&rest, '\n', &line)) {
      char url[HTS_URLMAXSIZE * 2];

      if (!hts_buf_put_span(HTS_BUF(url), line))
        continue;
      if (!st->hosts_given)
        control_add_start_host(opt, st, url);
      /* a proxy resolves the origin, so a lookup here would leak the name */
      if (hts_connects_direct(opt, url))
        control_add_start_addrs(opt, st, url);
    }
  }
  st->started = HTS_TRUE;
  st->events_was = opt->events;
  /* the CLI already set it, a library caller may not have */
  opt->events = HTS_TRUE;
  st->next_tick = st->idle.since = hts_mono_now();
  /* the agent sets up the crawl before its first request */
  hts_setpause(opt, 1);
  st->paused_by_us = st->idle.paused = HTS_TRUE;
  StringCat(fields, ",\"paused\":true");
  hts_events_line(opt, "control_ready", &fields);
  StringFree(fields);
  hts_log_print(opt, LOG_NOTICE,
                "control: reading commands from %s, paused, idle stop after "
                "%d seconds",
                path, opt->control_idle);
  return HTS_TRUE;
}

void hts_control_tick(httrackp *opt, int queued, int in_flight) {
  hts_control *const st = (hts_control *) opt->control_state;
  hts_mono now;

  if (st == NULL || !st->started)
    return;
  now = hts_mono_now();
  if (hts_mono_before(now, st->next_tick))
    return;
  st->next_tick = hts_mono_add_ms(now, CONTROL_TICK_MS);
  st->queued = queued;
  st->in_flight = in_flight;
  switch (hts_control_reader_poll(&st->reader, StringBuff(opt->control_file),
                                  now, control_line, st)) {
  case HTS_CONTROL_POLL_OK:
    st->poll_failure_logged = HTS_FALSE;
    break;
  case HTS_CONTROL_POLL_TOO_BIG: {
    String fields = STRING_EMPTY;

    st->poll_failure_logged = HTS_FALSE;
    hts_log_print(opt, LOG_WARNING,
                  "control: %s is over %d bytes, no command runs until it is "
                  "emptied",
                  StringBuff(opt->control_file), HTS_CONTROL_FILE_MAX);
    hts_json_field_string(&fields, "code", "too_big");
    hts_json_field_number(&fields, "max_bytes", HTS_CONTROL_FILE_MAX);
    hts_events_line(opt, "control_error", &fields);
    StringFree(fields);
  } break;
  case HTS_CONTROL_POLL_FAILED:
    if (!st->poll_failure_logged)
      hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "control: could not read %s",
                    StringBuff(opt->control_file));
    st->poll_failure_logged = HTS_TRUE;
    break;
  }
  /* any resume ends the pause an idle event waits for */
  if (st->idle_line.due && !opt->state._hts_setpause)
    st->idle_line.due = HTS_FALSE;
  control_queued_flush(st);
  control_step_check(st, now);
  if (st->idle_line.due && in_flight == 0)
    control_idle(st);
  control_release(st);
  /* once stopping, the idle stop has nothing left to do */
  if (!hts_run_is_ending(opt) &&
      hts_control_idle_tick(&st->idle, opt->state._hts_setpause != 0,
                            hts_mono_now(), opt->control_idle)) {
    String fields = STRING_EMPTY;

    hts_log_print(opt, LOG_WARNING,
                  "control: paused with no command for %d seconds, stopping",
                  opt->control_idle);
    hts_json_field_number(&fields, "seconds", opt->control_idle);
    hts_events_line(opt, "control_idle", &fields);
    StringFree(fields);
    /* now, keeping the cache for --continue */
    hts_request_stop(opt, HTS_TRUE);
  }
}

void hts_control_end(httrackp *opt) {
  hts_control *st;

  if (opt == NULL || opt->control_state == NULL)
    return;
  st = (hts_control *) opt->control_state;
  if (st->started) {
    opt->events = st->events_was;
    if (st->paused_by_us)
      hts_setpause(opt, 0);
  } else if (st->made.created) {
    const char *const path = StringBuff(opt->control_file);
    hts_control_meta now;
    const int fd = control_open(path, HTS_FALSE, &now);

    /* only the file made, not one put in its place since */
    if (fd != -1) {
      control_close(fd);
      if (now.device == st->made.device && now.node == st->made.node)
        (void) !UNLINK(path); /* best effort */
    }
  }
  while (st->pending != NULL)
    control_pending_pop(st);
  while (st->waiting != NULL) {
    control_pending *const p = st->waiting;

    st->waiting = p->next;
    control_pending_free(p);
  }
  hts_control_reader_free(&st->reader);
  TypedArrayFree(st->hosts);
  TypedArrayFree(st->start_addrs);
  if (st->fetched_urls != NULL)
    coucal_delete(&st->fetched_urls);
  if (st->queued_urls != NULL)
    coucal_delete(&st->queued_urls);
  while (st->nbreaks != 0)
    control_break_remove(st, 0);
  StringFree(st->step_id);
  StringFree(st->held.challenge);
  StringFree(st->held.fields);
  StringFree(st->held.also);
  StringFree(st->deferred);
  freet(st);
  opt->control_state = NULL;
}
