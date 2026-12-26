/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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

int bl_url_parse(const char *text, bl_url *url) {
  const char *p, *host, *end;
  size_t len;

  memset(url, 0, sizeof(*url));
  if (strncmp(text, "http://", 7) == 0) {
    strcpy(url->scheme, "http");
    url->port = 80;
    p = text + 7;
  } else if (strncmp(text, "https://", 8) == 0) {
    strcpy(url->scheme, "https");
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
    strcpy(url->path, "/");
  } else if (*p == '/' || *p == '?') {
    len = strcspn(p, "#");
    if (len + 2 > sizeof(url->path))
      return 0;
    url->path[0] = '\0';
    if (*p == '?')
      strcpy(url->path, "/");
    strncat(url->path, p, len);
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
  strcpy(out->path, location);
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
  char *data = NULL, *sep, *cl;
  size_t len = 0, cap = 0;
  int ok = 0, n;

  memset(resp, 0, sizeof(*resp));
  if (!conn_open(&c, url))
    goto out;
  host_for_url(url->host, host, sizeof(host));
  n = snprintf(head, sizeof(head),
               "%s %s HTTP/1.1\r\nHost: %s:%d\r\nConnection: close\r\n"
               "User-Agent: blfake/1\r\n%s",
               method, url->path, host, url->port, extra != NULL ? extra : "");
  if (n < 0 || (size_t) n >= sizeof(head) - 64)
    goto out;
  if (body != NULL)
    n += snprintf(head + n, sizeof(head) - (size_t) n,
                  "Content-Type: application/x-www-form-urlencoded\r\n"
                  "Content-Length: %u\r\n",
                  (unsigned) strlen(body));
  snprintf(head + n, sizeof(head) - (size_t) n, "\r\n");
  if (!conn_write(&c, head, strlen(head)) ||
      (body != NULL && !conn_write(&c, body, strlen(body))))
    goto out;
  for (;;) {
    if (cap - len < 4096) {
      char *grown = realloct(data, cap + 65536);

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
  *sep = '\0';
  resp->headers = strdupt(strchr(data, '\n') + 1);
  resp->body_len = len - (size_t) (sep + 4 - data);
  cl = resp->headers != NULL ? strcasestr(resp->headers, "Content-Length:")
                             : NULL;
  if (cl != NULL && (size_t) atol(cl + 15) < resp->body_len)
    resp->body_len = (size_t) atol(cl + 15);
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

  while (line != NULL && *line != '\0') {
    const char *eol = strchr(line, '\n');
    size_t llen = eol != NULL ? (size_t) (eol - line) : strlen(line);

    if (llen > nlen && strncasecmp(line, name, nlen) == 0 &&
        line[nlen] == ':' && nth-- == 0) {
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

char *bl_http_get_body(const char *url_text) {
  bl_url url;
  bl_resp resp;
  char *body;

  if (!bl_url_parse(url_text, &url) || !bl_http("GET", &url, NULL, NULL, &resp))
    return NULL;
  body = resp.body;
  resp.body = NULL;
  bl_resp_free(&resp);
  return body;
}

/* JSON: just enough for the test server's /state and ready line. */

static const char *skip_ws(const char *p) {
  while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
    p++;
  return p;
}

static bl_json *json_value(const char **pp, int depth);

static char *json_string(const char **pp) {
  const char *p = *pp + 1;
  size_t cap = strlen(p) + 1, len = 0;
  char *out = malloct(cap);

  if (out == NULL)
    return NULL;
  while (*p != '"') {
    char ch = *p;

    if (ch == '\0') {
      freet(out);
      return NULL;
    }
    if (ch == '\\') {
      p++;
      switch (*p) {
      case 'n':
        ch = '\n';
        break;
      case 't':
        ch = '\t';
        break;
      case 'r':
        ch = '\r';
        break;
      case 'b':
        ch = '\b';
        break;
      case 'f':
        ch = '\f';
        break;
      case 'u': {
        unsigned code = 0;
        int i;

        for (i = 1; i <= 4; i++) {
          if (!isxdigit((unsigned char) p[i])) {
            freet(out);
            return NULL;
          }
          code = code * 16 +
                 (unsigned) (isdigit((unsigned char) p[i])
                                 ? p[i] - '0'
                                 : (tolower((unsigned char) p[i]) - 'a' + 10));
        }
        p += 4;
        ch = code < 0x80 ? (char) code : '?';
        break;
      }
      case '\0':
        freet(out);
        return NULL;
      default:
        ch = *p;
      }
    }
    out[len++] = ch;
    p++;
  }
  out[len] = '\0';
  *pp = p + 1;
  return out;
}

static int json_push(bl_json *node, char *key, bl_json *item) {
  bl_json **items = realloct(node->items, (node->count + 1) * sizeof(*items));

  if (items == NULL)
    return 0;
  node->items = items;
  if (node->type == BL_J_OBJ) {
    char **keys = realloct(node->keys, (node->count + 1) * sizeof(*keys));

    if (keys == NULL)
      return 0;
    node->keys = keys;
    node->keys[node->count] = key;
  }
  node->items[node->count++] = item;
  return 1;
}

static bl_json *json_value(const char **pp, int depth) {
  const char *p = skip_ws(*pp);
  bl_json *node;

  if (depth > 32)
    return NULL;
  node = calloct(1, sizeof(*node));
  if (node == NULL)
    return NULL;
  if (*p == '{' || *p == '[') {
    char close = *p == '{' ? '}' : ']';

    node->type = *p == '{' ? BL_J_OBJ : BL_J_ARR;
    p = skip_ws(p + 1);
    while (*p != close) {
      char *key = NULL;
      bl_json *item;

      if (node->type == BL_J_OBJ) {
        if (*p != '"' || (key = json_string(&p)) == NULL)
          goto bad;
        p = skip_ws(p);
        if (*p++ != ':') {
          freet(key);
          goto bad;
        }
      }
      item = json_value(&p, depth + 1);
      if (item == NULL || !json_push(node, key, item)) {
        freet(key);
        bl_json_free(item);
        goto bad;
      }
      p = skip_ws(p);
      if (*p == ',')
        p = skip_ws(p + 1);
      else if (*p != close)
        goto bad;
    }
    p++;
  } else if (*p == '"') {
    node->type = BL_J_STR;
    node->str = json_string(&p);
    if (node->str == NULL)
      goto bad;
  } else if (strncmp(p, "null", 4) == 0) {
    node->type = BL_J_NULL;
    p += 4;
  } else if (strncmp(p, "true", 4) == 0) {
    node->type = BL_J_BOOL;
    node->num = 1;
    p += 4;
  } else if (strncmp(p, "false", 5) == 0) {
    node->type = BL_J_BOOL;
    p += 5;
  } else {
    char *end;

    node->type = BL_J_NUM;
    node->num = strtod(p, &end);
    if (end == p)
      goto bad;
    p = end;
  }
  *pp = p;
  return node;
bad:
  bl_json_free(node);
  return NULL;
}

bl_json *bl_json_parse(const char *text) {
  const char *p = text;

  return text != NULL ? json_value(&p, 0) : NULL;
}

void bl_json_free(bl_json *json) {
  size_t i;

  if (json == NULL)
    return;
  for (i = 0; i < json->count; i++) {
    bl_json_free(json->items[i]);
    if (json->keys != NULL)
      freet(json->keys[i]);
  }
  freet(json->items);
  freet(json->keys);
  freet(json->str);
  freet(json);
}

const bl_json *bl_json_get(const bl_json *obj, const char *key) {
  size_t i;

  if (obj == NULL || obj->type != BL_J_OBJ)
    return NULL;
  for (i = 0; i < obj->count; i++)
    if (strcmp(obj->keys[i], key) == 0)
      return obj->items[i];
  return NULL;
}

const char *bl_json_str(const bl_json *obj, const char *key) {
  const bl_json *v = bl_json_get(obj, key);

  return v != NULL && v->type == BL_J_STR ? v->str : NULL;
}
