/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The fake backend's loopback HTTP(S) client. Test code only. */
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

/* Sends one request to a loopback host and reads the whole reply, up to 16 MiB.
   EXTRA holds ready-made header lines, User-Agent included, or NULL. Returns 1
   when a status line came back. */
int bl_http(const char *method, const bl_url *url, const char *extra,
            const char *body, bl_resp *resp);

void bl_resp_free(bl_resp *resp);

/* Copies the Nth value of header NAME (case-insensitive) into OUT. Returns 1
   when it exists. */
int bl_header(const char *headers, const char *name, int nth, char *out,
              size_t out_size);

#endif
