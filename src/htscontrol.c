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
#include "htsctype.h"
#include "htsencoding.h"
#include "htsevents.h"
#include "htslib.h"
#include "htsmono.h"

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

#define CONTROL_STR_(x) #x
#define CONTROL_STR(x) CONTROL_STR_(x)

static const char *const error_names[HTS_CONTROL_ERROR_COUNT] = {
    "ok",          "bad_json", "too_long", "bad_request",
    "unknown_cmd", "bad_arg",  "ending"};

static const char *const verb_names[] = {
    HTS_SPAN_WORDS("pause", "resume", "stop", "status")};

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

/* Set key to "#" and the hash of line's bytes. Ids are kept as their JSON
   text, which never starts with '#', so the two kinds of keys never meet. */
static void line_hash_key(String *key, hts_span line) {
  const coucal_hashkeys h = coucal_hash_data(line.p, line.len);
  char hex[40];

  snprintf(hex, sizeof(hex), "#%llx.%llx", (unsigned long long) h.hash1,
           (unsigned long long) h.hash2);
  StringCopy(*key, hex);
}

/* Mark key seen, and say whether it was new. */
static hts_boolean reader_mark(hts_control_reader *r, const String *key) {
  if (coucal_exists(r->seen, StringBuff(*key)))
    return HTS_FALSE;
  coucal_write(r->seen, StringBuff(*key), 1);
  return HTS_TRUE;
}

/* Run fn on line unless r has seen its bytes or its id. */
static void reader_line(hts_control_reader *r, hts_span line,
                        hts_control_line_fn fn, void *arg) {
  hts_control_request req;
  String key = STRING_EMPTY;

  /* the same bytes cannot run again: skip them before parsing */
  line_hash_key(&key, line);
  if (!reader_mark(r, &key)) {
    StringFree(key);
    return;
  }
  r->parses++;
  if (line.len > HTS_CONTROL_LINE_MAX) {
    memset(&req, 0, sizeof(req));
    request_fail(&req, HTS_CONTROL_TOO_LONG,
                 "the line is over " CONTROL_STR(HTS_CONTROL_LINE_MAX) " bytes",
                 NULL);
  } else {
    hts_control_parse(line, &req);
  }
  if (StringNotEmpty(req.id))
    StringCopyN(key, StringBuff(req.id), StringLength(req.id));
  if (!StringNotEmpty(req.id) || reader_mark(r, &key))
    fn(arg, line, &req);
  StringFree(key);
  hts_control_request_free(&req);
}

void hts_control_reader_feed(hts_control_reader *r, hts_span text,
                             hts_control_line_fn fn, void *arg) {
  if (r->seen == NULL)
    r->seen = coucal_new(0);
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
  h = CreateFileW(wpath, create ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                  create ? OPEN_ALWAYS : OPEN_EXISTING,
                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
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
  struct stat st;
  const int fd = open(path,
                      (create ? O_RDWR | O_CREAT : O_RDONLY) | O_NOFOLLOW |
                          O_NONBLOCK | O_CLOEXEC,
                      S_IRUSR | S_IWUSR);

  if (fd == -1) {
    /* O_NOFOLLOW refuses a link with ELOOP */
    if (errno == ELOOP)
      errno = EINVAL;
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

/* Does text look like a command file: every line that is not blank starts
   with '{'? */
static hts_boolean looks_like_commands(hts_span text) {
  hts_boolean start = HTS_TRUE; /* at the start of a line, past its blanks */
  size_t i;

  for (i = 0; i < text.len; i++) {
    const char c = text.p[i];

    if (c == '\n')
      start = HTS_TRUE;
    else if (start && c != ' ' && c != '\t' && c != '\r') {
      if (c != '{')
        return HTS_FALSE;
      start = HTS_FALSE;
    }
  }
  return HTS_TRUE;
}

/* Names the engine writes into the mirror or the log folder. */
static const char *const engine_names[] = {
    "hts-log.txt",          "hts-err.txt",        "hts-events.jsonl",
    "hts-run.json",         "hts-manifest.jsonl", "hts-changes.json",
    "hts-in_progress.lock", "hts-paused.lock",    "hts-ioinfo.txt",
    "hts-debug.txt",        "hts-stats.txt",      "hts-track.txt"};

/* Is path one of engine_names, or inside an hts-cache folder? */
static hts_boolean engine_name(const char *path) {
  const char *name = path;
  const char *p;
  size_t i;

  for (p = path; *p != '\0'; p++) {
    if (*p == '/' || *p == '\\') {
      if ((size_t) (p - name) == strlen("hts-cache") &&
          strncmp(name, "hts-cache", p - name) == 0)
        return HTS_TRUE;
      name = p + 1;
    }
  }
  for (i = 0; i < sizeof(engine_names) / sizeof(engine_names[0]); i++)
    if (strcmp(name, engine_names[i]) == 0)
      return HTS_TRUE;
  return HTS_FALSE;
}

static const char *const file_why[HTS_CONTROL_FILE_STATUS_COUNT] = {
    "is usable", "cannot be created, opened or read",
    "is not a plain file: a link, a FIFO, a folder, or a file with several "
    "names",
    "exists and is not a control file; remove it or pick another name",
    "is a file the engine writes; pick another name"};

const char *hts_control_file_why(hts_control_file_status status) {
  return file_why[status];
}

hts_control_file_status hts_control_file_prepare(const char *path,
                                                 hts_boolean empty,
                                                 hts_control_meta *meta) {
  hts_control_meta m;
  hts_control_file_status status = HTS_CONTROL_FILE_OK;
  char *buf = NULL;
  size_t n = 0;
  int fd;

  if (engine_name(path))
    return HTS_CONTROL_FILE_ENGINE_NAME;
  fd = control_open(path, HTS_TRUE, &m);
  if (fd == -1)
    return errno == EINVAL ? HTS_CONTROL_FILE_NOT_PLAIN
                           : HTS_CONTROL_FILE_UNUSABLE;
  /* another name would let a write through it change the commands */
  if (m.links != 1) {
    status = HTS_CONTROL_FILE_NOT_PLAIN;
  } else if (m.size > HTS_CONTROL_FILE_MAX) {
    status = HTS_CONTROL_FILE_FOREIGN;
  } else if ((buf = malloct((size_t) m.size + 1)) == NULL ||
             !control_read(fd, buf, (size_t) m.size, &n)) {
    status = HTS_CONTROL_FILE_UNUSABLE;
  } else if (!looks_like_commands(hts_span_at(buf, n))) {
    status = HTS_CONTROL_FILE_FOREIGN;
  } else if (empty && m.size != 0) {
#ifdef _WIN32
    if (_chsize_s(fd, 0) != 0)
#else
    if (ftruncate(fd, 0) != 0)
#endif
      status = HTS_CONTROL_FILE_UNUSABLE;
    m.size = 0;
  }
  freet(buf);
  control_close(fd);
  if (meta != NULL)
    *meta = m;
  return status;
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
  coucal_hashkeys h;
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
  h = coucal_hash_data(buf, n);
  if (r->reads == 1 || h.hash1 != r->hash1 || h.hash2 != r->hash2) {
    r->hash1 = h.hash1;
    r->hash2 = h.hash2;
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
  if (r->seen != NULL)
    coucal_delete(&r->seen);
  memset(r, 0, sizeof(*r));
}

/* ------------------------------------------------------------ */
/* The channel                                                  */
/* ------------------------------------------------------------ */

typedef struct hts_control {
  httrackp *opt;
  struct hts_control *next; /* in guarded */
  hts_control_meta file;    /* what identifies the command file */
  hts_control_meta folder;  /* and the folder holding its name */
  String name;              /* that name, without the folder */
  hts_control_reader reader;
  hts_control_idle idle;
  hts_mono next_tick;
  hts_boolean events_was;   /* opt->events before --control set it */
  hts_boolean paused_by_us; /* the pause in force is ours */
  hts_boolean poll_failure_logged;
  int queued;
  int in_flight;
} hts_control;

/* The running channels, whose files no crawl may write. */
static htsmutex guarded_lock = HTSMUTEX_INIT;
static hts_control *guarded;
static volatile int guarded_count;

static void guard_add(hts_control *st) {
  hts_mutexlock(&guarded_lock);
  st->next = guarded;
  guarded = st;
  hts_store_release_int(&guarded_count, guarded_count + 1);
  hts_mutexrelease(&guarded_lock);
}

static void guard_remove(hts_control *st) {
  hts_control **p;

  hts_mutexlock(&guarded_lock);
  for (p = &guarded; *p != NULL; p = &(*p)->next) {
    if (*p == st) {
      *p = st->next;
      hts_store_release_int(&guarded_count, guarded_count - 1);
      break;
    }
  }
  hts_mutexrelease(&guarded_lock);
}

/* Fill m with the identity of the file fname names, following links. */
static hts_boolean path_identity(const char *fname, hts_control_meta *m) {
#ifdef _WIN32
  LPWSTR wpath = hts_pathToUCS2(fname);
  HANDLE h;
  DWORD attributes;
  hts_boolean ok;

  if (wpath == NULL)
    return HTS_FALSE;
  h = CreateFileW(wpath, 0,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                  OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
  freet(wpath);
  if (h == INVALID_HANDLE_VALUE)
    return HTS_FALSE;
  ok = handle_meta(h, m, &attributes);
  CloseHandle(h);
  return ok;
#else
  struct stat st;

  if (stat(fname, &st) != 0)
    return HTS_FALSE;
  m->device = (uint64_t) st.st_dev;
  m->node = (uint64_t) st.st_ino;
  return HTS_TRUE;
#endif
}

/* Point *name past the folder of path, and set folder to that folder. */
static void path_split(const char *path, String *folder, const char **name) {
  const char *p;

  *name = path;
  for (p = path; *p != '\0'; p++)
    if (*p == '/' || *p == '\\')
      *name = p + 1;
  if (*name == path)
    StringCopy(*folder, ".");
  else
    StringCopyN(*folder, path, (size_t) (*name - path));
}

static hts_boolean same_node(const hts_control_meta *a,
                             const hts_control_meta *b) {
  return a->device == b->device && a->node == b->node;
}

hts_boolean hts_control_guards(const char *fname) {
  hts_control_meta m, folder;
  hts_boolean is_file, has_folder;
  const char *name;
  String dir = STRING_EMPTY;
  const hts_control *st;

  if (hts_load_acquire_int(&guarded_count) == 0)
    return HTS_FALSE;
  memset(&m, 0, sizeof(m));
  memset(&folder, 0, sizeof(folder));
  /* the file, and a missing file's name, which a new file would take */
  is_file = path_identity(fname, &m);
  path_split(fname, &dir, &name);
  has_folder = path_identity(StringBuff(dir), &folder);
  StringFree(dir);
  hts_mutexlock(&guarded_lock);
  for (st = guarded; st != NULL; st = st->next) {
    if ((is_file && same_node(&st->file, &m)) ||
        (has_folder && same_node(&st->folder, &folder) &&
         hts_streq_ci(StringBuff(st->name), name))) {
      /* under the lock, which keeps st->opt alive */
      hts_log_print(st->opt, LOG_WARNING,
                    "control: not writing %s, which is the command file",
                    fname);
      break;
    }
  }
  hts_mutexrelease(&guarded_lock);
  if (st == NULL)
    return HTS_FALSE;
  errno = EACCES;
  return HTS_TRUE;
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

hts_boolean hts_control_start(httrackp *opt) {
  const char *const path = StringBuff(opt->control_file);
  hts_control *st;
  hts_control_file_status status;
  String fields = STRING_EMPTY;

  if (StringLength(opt->control_file) == 0)
    return HTS_TRUE;
  hts_control_end(opt);
  st = calloct(1, sizeof(*st));
  /* a command left from an earlier run must not act on this one */
  status = hts_control_file_prepare(path, HTS_TRUE, &st->file);
  if (status != HTS_CONTROL_FILE_OK) {
    hts_log_print(opt, LOG_ERROR, "control: %s %s", path,
                  hts_control_file_why(status));
    freet(st);
    return HTS_FALSE;
  }
  {
    String folder = STRING_EMPTY;
    const char *name;

    path_split(path, &folder, &name);
    StringCopy(st->name, name);
    if (!path_identity(StringBuff(folder), &st->folder))
      memset(&st->folder, 0, sizeof(st->folder));
    StringFree(folder);
  }
  st->opt = opt;
  st->events_was = opt->events;
  /* the CLI already set it, a library caller may not have */
  opt->events = HTS_TRUE;
  st->next_tick = st->idle.since = hts_mono_now();
  opt->control_state = st;
  guard_add(st);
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

  if (st == NULL)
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
  guard_remove(st);
  opt->events = st->events_was;
  if (st->paused_by_us)
    hts_setpause(opt, 0);
  hts_control_reader_free(&st->reader);
  StringFree(st->name);
  freet(st);
  opt->control_state = NULL;
}
