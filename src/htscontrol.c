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

#include "htscharset.h"
#include "htscore.h"
#include "htsencoding.h"
#include "htsevents.h"
#include "htslib.h"
#include "htsmono.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* A poll reads at most this much of the file, so a flood cannot stall the
   crawl. */
#define CONTROL_POLL_MAX (1024 * 1024)

/* The crawl thread reads the file at most this often. */
#define CONTROL_TICK_MS 100

/* A JSON string value is at most this many bytes, once decoded. */
#define CONTROL_STRING_MAX 4096

/* An id, a cmd or the subject of an error message is at most this many
   bytes. */
#define CONTROL_NAME_MAX 64

/* A request object holds at most this many fields. */
#define JSON_MEMBERS_MAX 16

#define CONTROL_STR_(x) #x
#define CONTROL_STR(x) CONTROL_STR_(x)

static const char *const error_names[HTS_CONTROL_ERROR_COUNT] = {
    "ok",          "bad_json", "too_long", "bad_request",
    "unknown_cmd", "bad_arg",  "ending"};

static const char *const verb_names[] = {
    HTS_SPAN_WORDS("pause", "resume", "stop", "status")};

/* ------------------------------------------------------------ */
/* The line reader                                              */
/* ------------------------------------------------------------ */

void hts_control_reader_feed(hts_control_reader *r, hts_span data,
                             hts_control_line_fn fn, void *arg) {
  r->offset += (LLint) data.len;
  while (!hts_span_empty(data)) {
    const size_t nl = hts_span_find(data, '\n');
    const hts_boolean ended = nl < data.len;

    if (r->skip == HTS_CONTROL_READING) {
      /* pending never exceeds the limit, so the subtraction cannot wrap */
      if (nl > HTS_CONTROL_LINE_MAX - StringLength(r->pending)) {
        r->skip = HTS_CONTROL_SKIP_LONG;
        StringClear(r->pending);
      } else {
        StringMemcat(r->pending, data.p, nl);
      }
    }
    if (!ended)
      break;
    data = hts_span_skip(data, nl + 1);
    r->after_newline = HTS_TRUE;
    if (r->skip == HTS_CONTROL_SKIP_LONG) {
      fn(arg, hts_span_at("", 0), HTS_TRUE);
    } else if (r->skip == HTS_CONTROL_READING) {
      hts_span line =
          hts_span_at(StringBuff(r->pending), StringLength(r->pending));

      if (hts_span_last(line) == '\r')
        line.len--;
      if (line.len != 0)
        fn(arg, line, HTS_FALSE);
      StringClear(r->pending);
    }
    r->skip = HTS_CONTROL_READING;
  }
}

hts_boolean hts_control_file_ready(const char *path) {
  STRUCT_STAT st;

  if (STAT(path, &st) != 0) {
    FILE *const fp = errno == ENOENT ? FOPEN(path, "ab") : NULL;

    if (fp == NULL || fclose(fp) != 0 || STAT(path, &st) != 0)
      return HTS_FALSE;
  }
  return S_ISREG(st.st_mode) ? HTS_TRUE : HTS_FALSE;
}

/* Read the device and node that identify the open file fp. */
static hts_boolean file_identity(FILE *fp, uint64_t *device, uint64_t *node) {
#ifdef _WIN32
  BY_HANDLE_FILE_INFORMATION info;
  const HANDLE h = (HANDLE) _get_osfhandle(_fileno(fp));

  if (h == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(h, &info))
    return HTS_FALSE;
  *device = info.dwVolumeSerialNumber;
  *node = ((uint64_t) info.nFileIndexHigh << 32) | info.nFileIndexLow;
#else
  struct stat st;

  if (fstat(fileno(fp), &st) != 0)
    return HTS_FALSE;
  *device = (uint64_t) st.st_dev;
  *node = (uint64_t) st.st_ino;
#endif
  return HTS_TRUE;
}

/* Open path for reading, never blocking on a FIFO. NULL when it is missing,
   with *missing set, or cannot be read. */
static FILE *reader_fopen(const char *path, hts_boolean *missing) {
  STRUCT_STAT st;

  *missing = HTS_FALSE;
  if (STAT(path, &st) != 0) {
    *missing = errno == ENOENT ? HTS_TRUE : HTS_FALSE;
    return NULL;
  }
  return S_ISREG(st.st_mode) ? FOPEN(path, "rb") : NULL;
}

/* Restart r at size, the end of the open file fp, after a shrink or a
   replacement. A line cut at that end is skipped up to its '\n'. */
static void reader_restart(hts_control_reader *r, FILE *fp, LLint size) {
  int last = '\n';

  if (size > 0 && fseeko(fp, size - 1, SEEK_SET) == 0)
    last = getc(fp);
  StringClear(r->pending);
  r->offset = size;
  r->after_newline = size > 0 && last == '\n';
  r->skip =
      size == 0 || last == '\n' ? HTS_CONTROL_READING : HTS_CONTROL_SKIP_LOST;
}

/* Does fp still hold pending, and the '\n' before it, where r read them? Only
   these bytes decide what the next line is, so a file that keeps them reads
   on as if appended to. */
static hts_boolean reader_kept(const hts_control_reader *r, FILE *fp) {
  const size_t n = StringLength(r->pending);
  const LLint from = r->offset - (LLint) n - (r->after_newline ? 1 : 0);
  size_t done = 0;

  /* a skipped line ends at the next '\n', whatever its bytes were */
  if (r->skip != HTS_CONTROL_READING)
    return HTS_TRUE;
  if (from < 0 || fseeko(fp, from, SEEK_SET) != 0)
    return HTS_FALSE;
  if (r->after_newline && getc(fp) != '\n')
    return HTS_FALSE;
  while (done < n) {
    char buf[8192];
    const size_t want = hts_min_size(n - done, sizeof(buf));

    if (fread(buf, 1, want, fp) != want ||
        memcmp(buf, StringBuff(r->pending) + done, want) != 0)
      return HTS_FALSE;
    done += want;
  }
  return HTS_TRUE;
}

hts_boolean hts_control_reader_open(hts_control_reader *r, const char *path) {
  hts_boolean missing;
  FILE *const fp = reader_fopen(path, &missing);
  LLint size;
  hts_boolean ok;

  if (fp == NULL)
    return HTS_FALSE;
  size = fpsize(fp);
  ok = size >= 0 && file_identity(fp, &r->device, &r->node);
  fclose(fp);
  if (!ok)
    return HTS_FALSE;
  StringClear(r->pending);
  r->offset = size;
  r->known = HTS_TRUE;
  /* the agent writes after control_ready, so its first line starts here */
  r->after_newline = HTS_FALSE;
  r->skip = HTS_CONTROL_READING;
  return HTS_TRUE;
}

hts_control_poll_result hts_control_reader_poll(hts_control_reader *r,
                                                const char *path,
                                                hts_control_line_fn fn,
                                                void *arg) {
  hts_boolean missing;
  FILE *const fp = reader_fopen(path, &missing);
  hts_control_poll_result res = HTS_CONTROL_POLL_OK;
  uint64_t device, node;
  LLint size;
  LLint left;

  if (fp == NULL) {
    if (!missing)
      return HTS_CONTROL_POLL_FAILED;
    /* a missing file reads as an empty one, and its next copy is new */
    r->known = HTS_FALSE;
    if (r->offset == 0 && StringLength(r->pending) == 0)
      return HTS_CONTROL_POLL_OK;
    StringClear(r->pending);
    r->offset = 0;
    r->after_newline = HTS_FALSE;
    r->skip = HTS_CONTROL_READING;
    return HTS_CONTROL_POLL_SHRUNK;
  }
  size = fpsize(fp);
  if (size < 0 || !file_identity(fp, &device, &node)) {
    fclose(fp);
    return HTS_CONTROL_POLL_FAILED;
  }
  if (r->known && (device != r->device || node != r->node))
    res = HTS_CONTROL_POLL_REPLACED;
  else if (size < r->offset)
    res = HTS_CONTROL_POLL_SHRUNK;
  else if (!reader_kept(r, fp))
    res = HTS_CONTROL_POLL_REPLACED;
  r->known = HTS_TRUE;
  r->device = device;
  r->node = node;
  if (res != HTS_CONTROL_POLL_OK) {
    reader_restart(r, fp, size);
    fclose(fp);
    return res;
  }
  left = hts_min_i64(size - r->offset, CONTROL_POLL_MAX);
  if (left > 0 && fseeko(fp, r->offset, SEEK_SET) != 0) {
    fclose(fp);
    return HTS_CONTROL_POLL_FAILED;
  }
  while (left > 0) {
    char buf[8192];
    const size_t n =
        fread(buf, 1, (size_t) hts_min_i64(left, (LLint) sizeof(buf)), fp);

    if (n == 0)
      break;
    left -= (LLint) n;
    hts_control_reader_feed(r, hts_span_at(buf, n), fn, arg);
  }
  fclose(fp);
  return HTS_CONTROL_POLL_OK;
}

void hts_control_reader_free(hts_control_reader *r) {
  StringFree(r->pending);
  r->skip = HTS_CONTROL_READING;
}

/* ------------------------------------------------------------ */
/* The strict JSON reader                                       */
/* ------------------------------------------------------------ */

/* An array holds strings, which no command reads yet. */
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

/* Read the array of strings at s, its '[' included. */
static hts_boolean json_array(hts_span *s, String *why) {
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
    if (!json_string(s, &item, why)) {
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
    return json_array(s, why);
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

static const json_member *json_find(const json_object *obj, const char *key) {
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
static void request_names(const json_object *obj, hts_control_request *req) {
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

/* Check the fields of a parsed request, and set its verb. */
static void request_check(const json_object *obj, hts_control_request *req) {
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
        !(req->verb == HTS_CONTROL_STOP && strcmp(key, "keep_resume") == 0)) {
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
}

hts_control_error hts_control_parse(hts_span line, hts_control_request *req) {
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
  return req->error;
}

void hts_control_request_free(hts_control_request *req) {
  StringFree(req->message);
  StringFree(req->id);
  StringFree(req->cmd);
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
/* The channel                                                  */
/* ------------------------------------------------------------ */

typedef struct hts_control {
  httrackp *opt;
  hts_control_reader reader;
  hts_control_idle idle;
  hts_mono next_tick;
  hts_boolean events_was;   /* opt->events before --control set it */
  hts_boolean paused_by_us; /* the pause in force is ours */
  hts_boolean poll_failure_logged;
  int queued;
  int in_flight;
} hts_control;

void hts_control_idle_command(hts_control_idle *c, hts_mono now) {
  c->since = now;
}

hts_boolean hts_control_idle_due(hts_control_idle *c, hts_boolean paused,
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
  StringAddchar(*result, '}');
}

/* Run req and append its reply fields to fields. */
static void control_run(hts_control *st, hts_control_request *req,
                        String *fields) {
  httrackp *const opt = st->opt;
  String result = STRING_EMPTY;

  if (req->error == HTS_CONTROL_OK &&
      (req->verb == HTS_CONTROL_PAUSE || req->verb == HTS_CONTROL_RESUME) &&
      hts_run_is_ending(opt))
    request_fail(req, HTS_CONTROL_ENDING, "the run is stopping", NULL);
  if (req->error != HTS_CONTROL_OK) {
    hts_control_reply_error(req, fields);
    return;
  }
  switch (req->verb) {
  case HTS_CONTROL_PAUSE:
    hts_setpause(opt, 1);
    st->paused_by_us = HTS_TRUE;
    StringCat(result, "{\"paused\":true}");
    break;
  case HTS_CONTROL_RESUME:
    hts_setpause(opt, 0);
    st->paused_by_us = HTS_FALSE;
    StringCat(result, "{\"paused\":false}");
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
  }
  reply_head(req, fields);
  StringCat(*fields, ",\"ok\":true,\"result\":");
  StringMemcat(*fields, StringBuff(result), StringLength(result));
  StringFree(result);
}

/* hts_control_line_fn: run one command line and write its reply. */
static void control_line(void *arg, hts_span line, hts_boolean too_long) {
  hts_control *const st = (hts_control *) arg;
  hts_control_request req;
  String fields = STRING_EMPTY;

  hts_control_idle_command(&st->idle, hts_mono_now());
  if (too_long) {
    memset(&req, 0, sizeof(req));
    request_fail(&req, HTS_CONTROL_TOO_LONG,
                 "the line is over " CONTROL_STR(HTS_CONTROL_LINE_MAX) " bytes",
                 NULL);
  } else {
    /* an error is answered like a result */
    (void) !hts_control_parse(line, &req);
  }
  control_run(st, &req, &fields);
  hts_events_line(st->opt, "reply", &fields);
  hts_control_request_free(&req);
  StringFree(fields);
}

hts_boolean hts_control_start(httrackp *opt) {
  const char *const path = StringBuff(opt->control_file);
  hts_control *st;
  String fields = STRING_EMPTY;

  if (StringLength(opt->control_file) == 0)
    return HTS_TRUE;
  hts_control_end(opt);
  st = calloct(1, sizeof(*st));
  /* a command left from an earlier run must not act on this one */
  if (!hts_control_file_ready(path) ||
      !hts_control_reader_open(&st->reader, path)) {
    hts_log_print(opt, LOG_ERROR | LOG_ERRNO,
                  "control: %s is not a regular file that can be read", path);
    hts_control_reader_free(&st->reader);
    freet(st);
    return HTS_FALSE;
  }
  st->opt = opt;
  st->events_was = opt->events;
  opt->events = HTS_TRUE;
  st->next_tick = st->idle.since = hts_mono_now();
  opt->control_state = st;
  /* the agent sets up the crawl before its first request */
  hts_setpause(opt, 1);
  st->paused_by_us = HTS_TRUE;
  hts_json_field_number(&fields, "offset", st->reader.offset);
  StringCat(fields, ",\"paused\":true");
  hts_events_line(opt, "control_ready", &fields);
  StringFree(fields);
  hts_log_print(opt, LOG_INFO, "control: reading commands from %s, paused",
                path);
  return HTS_TRUE;
}

/* Write the control_error event for a file that shrank or was replaced. */
static void control_reset(hts_control *st, const char *code) {
  String fields = STRING_EMPTY;

  hts_log_print(st->opt, LOG_WARNING,
                "control: the command file was %s, reading from its end", code);
  hts_json_field_string(&fields, "code", code);
  hts_json_field_number(&fields, "offset", st->reader.offset);
  hts_events_line(st->opt, "control_error", &fields);
  StringFree(fields);
}

void hts_control_tick(httrackp *opt, int queued, int in_flight) {
  hts_control *const st = (hts_control *) opt->control_state;
  hts_mono now;

  if (st == NULL)
    return;
  now = hts_mono_now();
  if (hts_mono_before(now, st->next_tick))
    return;
  st->next_tick = hts_mono_add_ms(now, CONTROL_TICK_MS);
  st->queued = queued;
  st->in_flight = in_flight;
  switch (hts_control_reader_poll(&st->reader, StringBuff(opt->control_file),
                                  control_line, st)) {
  case HTS_CONTROL_POLL_OK:
    st->poll_failure_logged = HTS_FALSE;
    break;
  case HTS_CONTROL_POLL_SHRUNK:
    control_reset(st, "truncated");
    break;
  case HTS_CONTROL_POLL_REPLACED:
    control_reset(st, "replaced");
    break;
  case HTS_CONTROL_POLL_FAILED:
    if (!st->poll_failure_logged)
      hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "control: could not read %s",
                    StringBuff(opt->control_file));
    st->poll_failure_logged = HTS_TRUE;
    break;
  }
  /* once stopping, the idle stop has nothing left to do */
  if (!hts_run_is_ending(opt) &&
      hts_control_idle_due(&st->idle, opt->state._hts_setpause != 0,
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
  opt->events = st->events_was;
  if (st->paused_by_us)
    hts_setpause(opt, 0);
  hts_control_reader_free(&st->reader);
  freet(st);
  opt->control_state = NULL;
}
