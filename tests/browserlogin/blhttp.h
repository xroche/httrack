/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Loopback HTTP(S) client and JSON reader shared by the conformance suite and
   the fake backend. Test code only. */
#ifndef BLHTTP_H
#define BLHTTP_H

#include <stddef.h>

typedef struct bl_url {
  char scheme[8]; /* "http" or "https" */
  char host[256];
  int port;
  char path[2048]; /* path and query, at least "/" */
} bl_url;

typedef struct bl_resp {
  int status;
  char *headers; /* the header block, one "Name: value\r\n" line each */
  char *body;    /* NUL-terminated */
  size_t body_len;
} bl_resp;

/* Parses an absolute http or https URL. Returns 1 on success. */
int bl_url_parse(const char *text, bl_url *url);

/* Resolves LOCATION against BASE into OUT. Returns 1 on success. */
int bl_url_resolve(const bl_url *base, const char *location, bl_url *out);

/* "scheme://host:port" of URL, the form on_page reports. */
void bl_url_site(const bl_url *url, char *out, size_t out_size);

/* "scheme://host:port/path" of URL. */
void bl_url_format(const bl_url *url, char *out, size_t out_size);

/* Does this build speak https? */
int bl_http_has_tls(void);

/* Sends one request to a loopback host and reads the whole reply. EXTRA holds
   ready-made header lines or NULL. Returns 1 when a status line came back. */
int bl_http(const char *method, const bl_url *url, const char *extra,
            const char *body, bl_resp *resp);

void bl_resp_free(bl_resp *resp);

/* Copies the Nth value of header NAME (case-insensitive) into OUT. Returns 1
   when it exists. */
int bl_header(const char *headers, const char *name, int nth, char *out,
              size_t out_size);

/* GET of a plain http URL; returns the body (caller frees) or NULL. */
char *bl_http_get_body(const char *url_text);

enum { BL_J_NULL, BL_J_BOOL, BL_J_NUM, BL_J_STR, BL_J_ARR, BL_J_OBJ };

typedef struct bl_json {
  int type;
  double num;
  char *str;
  size_t count;
  char **keys;            /* objects only */
  struct bl_json **items; /* array items or object values */
} bl_json;

/* Parses TEXT, or returns NULL. */
bl_json *bl_json_parse(const char *text);
void bl_json_free(bl_json *json);
/* Member KEY of an object, or NULL. */
const bl_json *bl_json_get(const bl_json *obj, const char *key);
/* String value of member KEY, or NULL. */
const char *bl_json_str(const bl_json *obj, const char *key);

#endif
