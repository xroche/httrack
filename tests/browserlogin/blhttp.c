/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET bl_sock;
#define BL_BAD_SOCK INVALID_SOCKET
#define bl_closesock closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
typedef int bl_sock;
#define BL_BAD_SOCK (-1)
#define bl_closesock close
#endif

#include "htssafe.h"
#include "blhttp.h"

#if HTS_USEOPENSSL
#include <openssl/ssl.h>
#endif

/* The largest reply bl_http() reads. */
#define BL_MAX_REPLY ((size_t) 16 << 20)

/* Does TEXT start with PREFIX, ignoring ASCII case? */
static int ci_prefix(const char *text, const char *prefix) {
  for (; *prefix != '\0'; text++, prefix++)
    if (tolower((unsigned char) *text) != tolower((unsigned char) *prefix))
      return 0;
  return 1;
}

int bl_url_parse(const char *text, bl_url *url) {
  const char *p, *host, *end;
  size_t len;

  memset(url, 0, sizeof(*url));
  if (strncmp(text, "http://", 7) == 0) {
    snprintf(url->scheme, sizeof(url->scheme), "http");
    url->port = 80;
    p = text + 7;
  } else if (strncmp(text, "https://", 8) == 0) {
    snprintf(url->scheme, sizeof(url->scheme), "https");
    url->port = 443;
    p = text + 8;
  } else {
    return 0;
  }
  host = p;
  if (*host == '[') {
    end = strchr(host, ']');
    if (end == NULL)
      return 0;
    len = (size_t) (end - host - 1);
    if (len >= sizeof(url->host))
      return 0;
    memcpy(url->host, host + 1, len);
    p = end + 1;
  } else {
    end = host + strcspn(host, ":/?#");
    len = (size_t) (end - host);
    if (len == 0 || len >= sizeof(url->host))
      return 0;
    memcpy(url->host, host, len);
    p = end;
  }
  for (len = 0; url->host[len] != '\0'; len++)
    url->host[len] = (char) tolower((unsigned char) url->host[len]);
  if (*p == ':') {
    url->port = atoi(p + 1);
    p += 1 + strspn(p + 1, "0123456789");
  }
  if (*p == '\0' || *p == '#') {
    snprintf(url->path, sizeof(url->path), "/");
  } else if (*p == '/' || *p == '?') {
    len = strcspn(p, "#");
    if (len + 2 > sizeof(url->path))
      return 0;
    snprintf(url->path, sizeof(url->path), "%s%.*s", *p == '?' ? "/" : "",
             (int) len, p);
  } else {
    return 0;
  }
  return url->port > 0 && url->port < 65536;
}

int bl_url_resolve(const bl_url *base, const char *location, bl_url *out) {
  if (strncmp(location, "http://", 7) == 0 ||
      strncmp(location, "https://", 8) == 0)
    return bl_url_parse(location, out);
  if (location[0] != '/' || strlen(location) >= sizeof(out->path))
    return 0;
  *out = *base;
  snprintf(out->path, sizeof(out->path), "%s", location);
  return 1;
}

static void host_for_url(const char *host, char *out, size_t out_size) {
  snprintf(out, out_size, strchr(host, ':') != NULL ? "[%s]" : "%s", host);
}

void bl_url_site(const bl_url *url, char *out, size_t out_size) {
  char host[300];

  host_for_url(url->host, host, sizeof(host));
  snprintf(out, out_size, "%s://%s:%d", url->scheme, host, url->port);
}

void bl_url_format(const bl_url *url, char *out, size_t out_size) {
  char site[400];

  bl_url_site(url, site, sizeof(site));
  snprintf(out, out_size, "%s%s", site, url->path);
}

int bl_http_has_tls(void) { return HTS_USEOPENSSL ? 1 : 0; }

/* Browsers resolve every *.localhost name to the loopback themselves. */
static int loopback_addr(const char *host, struct sockaddr_storage *ss,
                         socklen_t *len) {
  size_t n = strlen(host);

  memset(ss, 0, sizeof(*ss));
  if (strcmp(host, "::1") == 0) {
    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *) ss;

    in6->sin6_family = AF_INET6;
    inet_pton(AF_INET6, "::1", &in6->sin6_addr);
    *len = sizeof(*in6);
    return 1;
  }
  if (strcmp(host, "localhost") == 0 || strcmp(host, "127.0.0.1") == 0 ||
      (n > 10 && strcmp(host + n - 10, ".localhost") == 0)) {
    struct sockaddr_in *in4 = (struct sockaddr_in *) ss;

    in4->sin_family = AF_INET;
    in4->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    *len = sizeof(*in4);
    return 1;
  }
  return 0;
}

typedef struct conn {
  bl_sock fd;
#if HTS_USEOPENSSL
  SSL_CTX *ctx;
  SSL *ssl;
#endif
} conn;

static int conn_write(conn *c, const char *data, size_t len) {
  while (len > 0) {
    int n;
#if HTS_USEOPENSSL
    if (c->ssl != NULL)
      n = SSL_write(c->ssl, data, (int) len);
    else
#endif
      n = (int) send(c->fd, data, len, 0);
    if (n <= 0)
      return 0;
    data += n;
    len -= (size_t) n;
  }
  return 1;
}

static int conn_read(conn *c, char *buf, size_t size) {
#if HTS_USEOPENSSL
  if (c->ssl != NULL)
    return SSL_read(c->ssl, buf, (int) size);
#endif
  return (int) recv(c->fd, buf, size, 0);
}

static void conn_close(conn *c) {
#if HTS_USEOPENSSL
  if (c->ssl != NULL)
    SSL_free(c->ssl);
  if (c->ctx != NULL)
    SSL_CTX_free(c->ctx);
#endif
  if (c->fd != BL_BAD_SOCK)
    bl_closesock(c->fd);
}

static int conn_open(conn *c, const bl_url *url) {
  struct sockaddr_storage ss;
  socklen_t len;
#ifdef _WIN32
  DWORD tv = 10000;
#else
  struct timeval tv = {10, 0};
#endif

  memset(c, 0, sizeof(*c));
  c->fd = BL_BAD_SOCK;
  if (!loopback_addr(url->host, &ss, &len))
    return 0;
  ((struct sockaddr_in *) &ss)->sin_port = htons((unsigned short) url->port);
  c->fd = socket(ss.ss_family, SOCK_STREAM, 0);
  if (c->fd == BL_BAD_SOCK)
    return 0;
  setsockopt(c->fd, SOL_SOCKET, SO_RCVTIMEO, (const char *) &tv, sizeof(tv));
  if (connect(c->fd, (struct sockaddr *) &ss, len) != 0)
    return 0;
  if (strcmp(url->scheme, "https") == 0) {
#if HTS_USEOPENSSL
    c->ctx = SSL_CTX_new(TLS_client_method());
    if (c->ctx == NULL)
      return 0;
    /* The test server's certificate is self-signed; a real backend pins it. */
    SSL_CTX_set_verify(c->ctx, SSL_VERIFY_NONE, NULL);
    c->ssl = SSL_new(c->ctx);
    if (c->ssl == NULL)
      return 0;
    SSL_set_fd(c->ssl, (int) c->fd);
    SSL_set_tlsext_host_name(c->ssl, url->host);
    if (SSL_connect(c->ssl) != 1)
      return 0;
#else
    return 0;
#endif
  }
  return 1;
}

int bl_http(const char *method, const bl_url *url, const char *extra,
            const char *body, bl_resp *resp) {
  conn c;
  char host[300], head[8192];
  char *data = NULL, *sep, *eol, *line;
  size_t len = 0, cap = 0, used;
  int ok = 0, n;

  memset(resp, 0, sizeof(*resp));
  if (!conn_open(&c, url))
    goto out;
  host_for_url(url->host, host, sizeof(host));
  n = snprintf(head, sizeof(head),
               "%s %s HTTP/1.1\r\nHost: %s:%d\r\nConnection: close\r\n%s",
               method, url->path, host, url->port, extra != NULL ? extra : "");
  if (n < 0 || (size_t) n >= sizeof(head))
    goto out;
  used = (size_t) n;
  if (body != NULL) {
    n = snprintf(head + used, sizeof(head) - used,
                 "Content-Type: application/x-www-form-urlencoded\r\n"
                 "Content-Length: %u\r\n",
                 (unsigned) strlen(body));
    if (n < 0 || (size_t) n >= sizeof(head) - used)
      goto out;
    used += (size_t) n;
  }
  n = snprintf(head + used, sizeof(head) - used, "\r\n");
  if (n < 0 || (size_t) n >= sizeof(head) - used)
    goto out;
  if (!conn_write(&c, head, strlen(head)) ||
      (body != NULL && !conn_write(&c, body, strlen(body))))
    goto out;
  for (;;) {
    if (cap - len < 4096) {
      char *grown;

      if (cap >= BL_MAX_REPLY)
        goto out;
      grown = realloct(data, cap + 65536);
      if (grown == NULL)
        goto out;
      data = grown;
      cap += 65536;
    }
    n = conn_read(&c, data + len, cap - len - 1);
    if (n <= 0)
      break;
    len += (size_t) n;
  }
  if (data == NULL)
    goto out;
  data[len] = '\0';
  sep = strstr(data, "\r\n\r\n");
  if (sep == NULL || strncmp(data, "HTTP/1.", 7) != 0)
    goto out;
  resp->status = atoi(data + 9);
  /* The status line ends at the first newline, which may be the blank line. */
  eol = strchr(data, '\n');
  *sep = '\0';
  resp->headers = strdupt(eol != NULL && eol < sep ? eol + 1 : "");
  resp->body_len = len - (size_t) (sep + 4 - data);
  for (line = resp->headers; line != NULL && *line != '\0';
       line = strchr(line, '\n') != NULL ? strchr(line, '\n') + 1 : NULL)
    if (ci_prefix(line, "Content-Length:") &&
        (size_t) atol(line + 15) < resp->body_len)
      resp->body_len = (size_t) atol(line + 15);
  resp->body = malloct(resp->body_len + 1);
  if (resp->headers == NULL || resp->body == NULL)
    goto out;
  memcpy(resp->body, sep + 4, resp->body_len);
  resp->body[resp->body_len] = '\0';
  ok = 1;
out:
  freet(data);
  conn_close(&c);
  if (!ok)
    bl_resp_free(resp);
  return ok;
}

void bl_resp_free(bl_resp *resp) {
  freet(resp->headers);
  freet(resp->body);
  resp->status = 0;
}

int bl_header(const char *headers, const char *name, int nth, char *out,
              size_t out_size) {
  const char *line = headers;
  size_t nlen = strlen(name);

  if (out_size == 0)
    return 0;
  while (line != NULL && *line != '\0') {
    const char *eol = strchr(line, '\n');
    size_t llen = eol != NULL ? (size_t) (eol - line) : strlen(line);

    if (llen > nlen && ci_prefix(line, name) && line[nlen] == ':' &&
        nth-- == 0) {
      const char *v = line + nlen + 1;
      size_t vlen;

      while (*v == ' ')
        v++;
      vlen = llen - (size_t) (v - line);
      while (vlen > 0 && (v[vlen - 1] == '\r' || v[vlen - 1] == ' '))
        vlen--;
      if (vlen >= out_size)
        vlen = out_size - 1;
      memcpy(out, v, vlen);
      out[vlen] = '\0';
      return 1;
    }
    line = eol != NULL ? eol + 1 : NULL;
  }
  return 0;
}
