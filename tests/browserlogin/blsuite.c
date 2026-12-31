/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2026 Xavier Roche and other contributors */
/* The conformance suite for the browser login API, declared in blsuite.h. It
   drives one backend against the shared test server, blserver.py. It needs
   C99, libc, the OS's threads, sockets and folder calls, and the two
   browser-login headers, htsbrowserlogin.h and htsbrowserlogin_test.h. So a
   GUI can build it from its httrack clone with nothing else. */
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <direct.h>
#include <tlhelp32.h>
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif
#else
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#ifdef __APPLE__
#include <libproc.h>
#endif
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#include "blsuite.h"

/* The User-Agent the suite configures, checked in on_info and on the wire. */
#define SUITE_UA "blsuite/1"
/* printf-style checking of the suite's own format strings. */
#if defined(__GNUC__)
#define BL_PRINTF(fmt, args) __attribute__((format(printf, fmt, args)))
#else
#define BL_PRINTF(fmt, args)
#endif

/* The OS layer: threads, a lock, sleeps, folders and sockets. */
#ifdef _WIN32
typedef DWORD bl_tid;
typedef HANDLE bl_thread;
typedef SOCKET bl_sock;
#define BL_BAD_SOCK INVALID_SOCKET
#define bl_closesock closesocket

static bl_tid self_tid(void) { return GetCurrentThreadId(); }

static int same_tid(bl_tid a, bl_tid b) { return a == b; }

static void sleep_ms(unsigned ms) { Sleep(ms); }

static uint64_t mono_ms(void) { return GetTickCount64(); }

/* The suite's lock, and the report queue's own. */
static CRITICAL_SECTION lock_cs, report_cs;

static void lock_init(void) {
  InitializeCriticalSection(&lock_cs);
  InitializeCriticalSection(&report_cs);
}

static void lock(void) { EnterCriticalSection(&lock_cs); }

static void unlock(void) { LeaveCriticalSection(&lock_cs); }

static void report_lock(void) { EnterCriticalSection(&report_cs); }

static void report_unlock(void) { LeaveCriticalSection(&report_cs); }

typedef struct thread_start {
  void (*fn)(void *);
  void *arg;
} thread_start;

static DWORD WINAPI thread_main(LPVOID p) {
  thread_start s = *(thread_start *) p;

  free(p);
  s.fn(s.arg);
  return 0;
}

static int thread_spawn(bl_thread *t, void (*fn)(void *), void *arg) {
  thread_start *s = malloc(sizeof(*s));

  if (s == NULL)
    return 0;
  s->fn = fn;
  s->arg = arg;
  *t = CreateThread(NULL, 0, thread_main, s, 0, NULL);
  if (*t == NULL)
    free(s);
  return *t != NULL;
}

static void thread_join(bl_thread t) {
  WaitForSingleObject(t, INFINITE);
  CloseHandle(t);
}

static int make_dir(const char *path) { return _mkdir(path) == 0; }

static int set_env(const char *name, const char *value) {
  return _putenv_s(name, value) == 0;
}

static int is_dir(const char *path) {
  DWORD a = GetFileAttributesA(path);

  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static int full_path(const char *path, char *out, size_t size) {
  return _fullpath(out, path, size) != NULL;
}

static int current_dir(char *out, size_t size) {
  return _getcwd(out, (int) size) != NULL;
}
#else
typedef pthread_t bl_tid;
typedef pthread_t bl_thread;
typedef int bl_sock;
#define BL_BAD_SOCK (-1)
#define bl_closesock close

static bl_tid self_tid(void) { return pthread_self(); }

static int same_tid(bl_tid a, bl_tid b) { return pthread_equal(a, b); }

static void sleep_ms(unsigned ms) {
  struct timespec ts;

  ts.tv_sec = (time_t) (ms / 1000);
  ts.tv_nsec = (long) (ms % 1000) * 1000000L;
  nanosleep(&ts, NULL);
}

static uint64_t mono_ms(void) {
  struct timespec ts;

  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t) ts.tv_sec * 1000 + (uint64_t) ts.tv_nsec / 1000000;
}

/* The suite's lock, and the report queue's own. */
static pthread_mutex_t lock_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t report_mx = PTHREAD_MUTEX_INITIALIZER;

static void lock_init(void) {}

static void lock(void) { pthread_mutex_lock(&lock_mx); }

static void unlock(void) { pthread_mutex_unlock(&lock_mx); }

static void report_lock(void) { pthread_mutex_lock(&report_mx); }

static void report_unlock(void) { pthread_mutex_unlock(&report_mx); }

typedef struct thread_start {
  void (*fn)(void *);
  void *arg;
} thread_start;

static void *thread_main(void *p) {
  thread_start s = *(thread_start *) p;

  free(p);
  s.fn(s.arg);
  return NULL;
}

static int thread_spawn(bl_thread *t, void (*fn)(void *), void *arg) {
  thread_start *s = malloc(sizeof(*s));

  if (s == NULL)
    return 0;
  s->fn = fn;
  s->arg = arg;
  if (pthread_create(t, NULL, thread_main, s) != 0) {
    free(s);
    return 0;
  }
  return 1;
}

static void thread_join(bl_thread t) { pthread_join(t, NULL); }

static int make_dir(const char *path) { return mkdir(path, 0700) == 0; }

static int set_env(const char *name, const char *value) {
  return setenv(name, value, 1) == 0;
}

static int is_dir(const char *path) {
  struct stat st;

  return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int full_path(const char *path, char *out, size_t size) {
  char *real = realpath(path, NULL);
  int ok = real != NULL && strlen(real) < size;

  if (ok)
    memcpy(out, real, strlen(real) + 1);
  free(real);
  return ok;
}

static int current_dir(char *out, size_t size) {
  return getcwd(out, size) != NULL;
}
#endif

/* Bounded string copies: they never overrun, and cut what does not fit. */
static void copy(char *dst, size_t size, const char *src) {
  if (size > 0)
    snprintf(dst, size, "%s", src != NULL ? src : "");
}

static void append(char *dst, size_t size, const char *src) {
  size_t len = strlen(dst);

  if (len < size)
    snprintf(dst + len, size - len, "%s", src);
}

/* Is PATH inside folder DIR, or DIR itself? */
static int path_inside(const char *path, const char *dir) {
  size_t n = strlen(dir);

  return n > 0 && strncmp(path, dir, n) == 0 &&
         (path[n] == '\0' || path[n] == '/' || path[n] == '\\');
}

/* JSON: just enough for the test server's replies. */
enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };

typedef struct jnode {
  int type;
  double num;
  char *str;
  size_t count, cap;
  char **keys;          /* objects only */
  struct jnode **items; /* array items or object values */
} jnode;

static void jfree(jnode *j) {
  size_t i;

  if (j == NULL)
    return;
  for (i = 0; i < j->count; i++) {
    jfree(j->items[i]);
    if (j->keys != NULL)
      free(j->keys[i]);
  }
  free(j->items);
  free(j->keys);
  free(j->str);
  free(j);
}

static const char *skip_ws(const char *p) {
  while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
    p++;
  return p;
}

static int hex_digit(char c) {
  return c >= '0' && c <= '9'   ? c - '0'
         : c >= 'a' && c <= 'f' ? c - 'a' + 10
         : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                : -1;
}

static char *jstring(const char **pp) {
  const char *p = *pp + 1, *q = p;
  char *out;
  size_t len = 0;

  /* Sized to this string alone, which decoding only shortens. */
  while (*q != '\0' && *q != '"')
    q += q[0] == '\\' && q[1] != '\0' ? 2 : 1;
  out = malloc((size_t) (q - p) + 1);
  if (out == NULL)
    return NULL;
  while (*p != '"') {
    char ch = *p;

    if (ch == '\0')
      goto bad;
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
          int d = hex_digit(p[i]);

          if (d < 0)
            goto bad;
          code = code * 16 + (unsigned) d;
        }
        p += 4;
        ch = code < 0x80 ? (char) code : '?';
        break;
      }
      case '\0':
        goto bad;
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
bad:
  free(out);
  return NULL;
}

static int jpush(jnode *node, char *key, jnode *item) {
  /* The array doubles, since a long /log has thousands of items. */
  if (node->count == node->cap) {
    size_t cap = node->cap > 0 ? node->cap * 2 : 8;
    jnode **items = realloc(node->items, cap * sizeof(*items));

    if (items == NULL)
      return 0;
    node->items = items;
    if (node->type == J_OBJ) {
      char **keys = realloc(node->keys, cap * sizeof(*keys));

      if (keys == NULL)
        return 0;
      node->keys = keys;
    }
    node->cap = cap;
  }
  if (node->type == J_OBJ)
    node->keys[node->count] = key;
  node->items[node->count++] = item;
  return 1;
}

/* Reads the JSON number at *PP, '.' in any locale. Returns 0 if none. */
static int jnumber(const char **pp, double *out) {
  const char *p = *pp;
  double v = 0, scale = 1;
  int neg = 0, exp = 0, eneg = 0, digits = 0;

  if (*p == '-') {
    neg = 1;
    p++;
  }
  for (; *p >= '0' && *p <= '9'; p++, digits++)
    v = v * 10 + (*p - '0');
  if (*p == '.')
    for (p++; *p >= '0' && *p <= '9'; p++, digits++, exp--)
      v = v * 10 + (*p - '0');
  if (digits == 0)
    return 0;
  if (*p == 'e' || *p == 'E') {
    int e = 0;

    p++;
    if (*p == '+' || *p == '-')
      eneg = *p++ == '-';
    if (*p < '0' || *p > '9')
      return 0;
    for (; *p >= '0' && *p <= '9'; p++)
      if (e < 1000)
        e = e * 10 + (*p - '0');
    exp += eneg ? -e : e;
  }
  for (; exp > 0; exp--)
    v *= 10;
  for (; exp < 0; exp++)
    if (scale < 1e300)
      scale *= 10;
    else
      v /= 10;
  *out = (neg ? -v : v) / scale;
  *pp = p;
  return 1;
}

static jnode *jvalue(const char **pp, int depth) {
  const char *p = skip_ws(*pp);
  jnode *node;

  if (depth > 32 || (node = calloc(1, sizeof(*node))) == NULL)
    return NULL;
  if (*p == '{' || *p == '[') {
    char close = *p == '{' ? '}' : ']';

    node->type = *p == '{' ? J_OBJ : J_ARR;
    p = skip_ws(p + 1);
    while (*p != close) {
      char *key = NULL;
      jnode *item;

      if (node->type == J_OBJ) {
        if (*p != '"' || (key = jstring(&p)) == NULL)
          goto bad;
        p = skip_ws(p);
        if (*p++ != ':') {
          free(key);
          goto bad;
        }
      }
      item = jvalue(&p, depth + 1);
      if (item == NULL || !jpush(node, key, item)) {
        free(key);
        jfree(item);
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
    node->type = J_STR;
    if ((node->str = jstring(&p)) == NULL)
      goto bad;
  } else if (strncmp(p, "null", 4) == 0) {
    p += 4;
  } else if (strncmp(p, "true", 4) == 0) {
    node->type = J_BOOL;
    node->num = 1;
    p += 4;
  } else if (strncmp(p, "false", 5) == 0) {
    node->type = J_BOOL;
    p += 5;
  } else {
    node->type = J_NUM;
    if (!jnumber(&p, &node->num))
      goto bad;
  }
  *pp = p;
  return node;
bad:
  jfree(node);
  return NULL;
}

static jnode *jparse(const char *text) {
  const char *p = text;

  return text != NULL ? jvalue(&p, 0) : NULL;
}

/* Returns member KEY of an object, or NULL. */
static const jnode *jget(const jnode *obj, const char *key) {
  size_t i;

  if (obj == NULL || obj->type != J_OBJ)
    return NULL;
  for (i = 0; i < obj->count; i++)
    if (strcmp(obj->keys[i], key) == 0)
      return obj->items[i];
  return NULL;
}

/* Returns the string member KEY of an object, or NULL. */
static const char *jstr(const jnode *obj, const char *key) {
  const jnode *v = jget(obj, key);

  return v != NULL && v->type == J_STR ? v->str : NULL;
}

/* The suite reaches the test server over plain http on the IPv4 loopback. */
static char srv_host[64];
static int srv_port;

static int srv_init(const char *http_url) {
  const char *p, *colon;

  if (http_url == NULL || strncmp(http_url, "http://", 7) != 0)
    return 0;
  p = http_url + 7;
  colon = strrchr(p, ':');
  if (colon == NULL || (size_t) (colon - p) >= sizeof(srv_host))
    return 0;
  memcpy(srv_host, p, (size_t) (colon - p));
  srv_host[colon - p] = '\0';
  srv_port = atoi(colon + 1);
  return srv_port > 0 && srv_port < 65536;
}

/* One GET of PATH. Returns the whole body of a 200, or NULL. */
static char *srv_get_once(const char *path) {
  struct sockaddr_in sa;
  bl_sock fd;
  char req[1200], *data = NULL, *sep, *body = NULL;
  size_t len = 0, cap = 0;
  int n;
#ifdef _WIN32
  DWORD tv = 10000;
#else
  struct timeval tv = {10, 0};
#endif

  n = snprintf(req, sizeof(req),
               "GET %s HTTP/1.0\r\nHost: %s:%d\r\nConnection: close\r\n\r\n",
               path, srv_host, srv_port);
  if (n < 0 || (size_t) n >= sizeof(req))
    return NULL;
  memset(&sa, 0, sizeof(sa));
  sa.sin_family = AF_INET;
  sa.sin_port = htons((unsigned short) srv_port);
  if (inet_pton(AF_INET, srv_host, &sa.sin_addr) != 1)
    return NULL;
  fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd == BL_BAD_SOCK)
    return NULL;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *) &tv, sizeof(tv));
  if (connect(fd, (struct sockaddr *) &sa, sizeof(sa)) != 0 ||
      send(fd, req, (size_t) n, 0) != n)
    goto out;
  for (;;) {
    if (cap - len < 4096) {
      char *grown;

      if (cap >= (size_t) 64 << 20)
        goto out;
      grown = realloc(data, cap > 0 ? cap * 2 : 65536);
      if (grown == NULL)
        goto out;
      data = grown;
      cap = cap > 0 ? cap * 2 : 65536;
    }
    n = (int) recv(fd, data + len, (int) (cap - len - 1), 0);
#ifndef _WIN32
    if (n < 0 && errno == EINTR)
      continue;
#endif
    if (n <= 0)
      break;
    len += (size_t) n;
  }
  if (data == NULL)
    goto out;
  data[len] = '\0';
  sep = strstr(data, "\r\n\r\n");
  if (sep != NULL && strncmp(data, "HTTP/1.", 7) == 0 && len > 12 &&
      atoi(data + 9) == 200) {
    const size_t got = len - (size_t) (sep + 4 - data);
    const char *cl = strstr(data, "\r\nContent-Length:");

    /* A short read ends the loop like a clean close, so count the body. */
    if ((cl == NULL || cl > sep || strtoul(cl + 17, NULL, 10) == got) &&
        (body = malloc(got + 1)) != NULL)
      memcpy(body, sep + 4, got + 1);
  }
out:
  free(data);
  bl_closesock(fd);
  return body;
}

/* GET of PATH on the server. Returns the body of a 200 (the caller frees it),
   or NULL. Retrying is safe: /reset and /expire are idempotent, and the
   reply of /state?reset=1 is discarded. */
static char *srv_get(const char *path) {
  char *body = NULL;
  int attempt;

  for (attempt = 0; attempt < 3 && body == NULL; attempt++) {
    if (attempt > 0)
      sleep_ms(200);
    body = srv_get_once(path);
  }
  return body;
}

static jnode *server_json(const char *path) {
  char *body = srv_get(path);
  jnode *j = jparse(body);

  free(body);
  return j;
}

static void server_reset(void) { jfree(server_json("/reset")); }

/* The server's last `issued` entry, or NULL. */
static const jnode *last_issued(const jnode *state) {
  const jnode *issued = jget(state, "issued");

  if (issued == NULL || issued->type != J_ARR || issued->count == 0)
    return NULL;
  return issued->items[issued->count - 1];
}

/* Does the server's /log count PATH as the suite's own request? */
static int is_control_path(const char *path) {
  static const char *const control[] = {"/state", "/log", "/reset", "/quit",
                                        "/expire"};
  size_t i, n;

  for (i = 0; i < sizeof(control) / sizeof(control[0]); i++) {
    n = strlen(control[i]);
    if (strncmp(path, control[i], n) == 0 &&
        (path[n] == '\0' || path[n] == '?'))
      return 1;
  }
  return 0;
}

typedef struct engine {
  const char *name;
  const char *const *unsupported; /* test calls that may answer UNSUPPORTED */
  int samesite_unknown;           /* same_site may be -1: Qt has no SameSite */
  int reports_redirect_sites; /* on_page reports a site that only sent a 302 */
  int has_runtime_folder_var; /* a variable points the runtime at a folder */
  /* An empty runtime folder may answer available() 1, then open() NO_BROWSER.
   */
  int absent_may_be_available;
  /* A cookie whose value stays readable in the profile on disk, or NULL when
     the engine encrypts them, so the disk checks rest on the storage marker. */
  const char *disk_cookie;
  /* Does a KEEP profile write its login into the folder the suite names? Then
     it is the positive control of the MEMORY disk scan. */
  int keep_in_named_folder;
  uint32_t flush_ms;    /* how long a KEEP profile may take to reach the disk */
  uint32_t session_ms;  /* how long one automated session may take */
  int script_close;     /* window.close() from the page ends as DONE_WINDOW */
  int browser_is_child; /* the browser runs as child processes of the host */
} engine;

static const char *const none[] = {NULL};
static const char *const wk_skips[] = {"accept_language", "crash_renderer",
                                       NULL};
/* Qt cannot read a closed KEEP folder in cookies(), and on_page does not
   report its popups' pages yet. */
static const char *const qt_skips[] = {"cookies", "popup", NULL};
/* Chromium refuses window.close() after a navigation. Only the fake and
   WebView2 run the browser as children of the host process. WebKit keeps its
   cookies under the real home folder, whatever HOME says, so its KEEP profile
   cannot be the disk control. */
static const engine engines[] = {
    {.name = "fake",
     .unsupported = none,
     .reports_redirect_sites = 1,
     .has_runtime_folder_var = 1,
     .disk_cookie = "sid",
     .keep_in_named_folder = 1,
     .flush_ms = 3000,
     .session_ms = 15000,
     .script_close = 1,
     .browser_is_child = 1},
    {.name = "webview2",
     .unsupported = none,
     .reports_redirect_sites = 1,
     .has_runtime_folder_var = 1,
     .keep_in_named_folder = 1,
     .flush_ms = 45000,
     .session_ms = 30000,
     .browser_is_child = 1},
    {.name = "qt",
     .unsupported = qt_skips,
     .samesite_unknown = 1,
     .has_runtime_folder_var = 1,
     .absent_may_be_available = 1,
     .keep_in_named_folder = 1,
     .flush_ms = 45000,
     .session_ms = 30000},
    {.name = "wkwebview",
     .unsupported = wk_skips,
     .samesite_unknown = 1,
     .reports_redirect_sites = 1,
     .flush_ms = 45000,
     .session_ms = 30000},
};

enum { K_OPEN, K_HELP, K_CLEAR, K_PAGE, K_INFO, K_COOKIE, K_FINISHED, K_TRACE };

typedef struct event {
  int kind;
  hts_browser_login_id id;
  int on_gui;
  int32_t code; /* result, trace event */
  int32_t status;
  char text[600];  /* cookie name, info key, page site, trace url */
  char text2[600]; /* cookie value, info value, trace detail */
} event;

typedef struct cookie_rec {
  hts_browser_login_id id;
  char name[64], value[256], domain[256], path[256];
  int32_t secure, http_only, host_only, same_site, reserved;
  int64_t expires;
  uint32_t size;
  int on_gui;
} cookie_rec;

#define MAX_EVENTS 8192
#define MAX_COOKIES 1024
#define MAX_IDS 1024
static event events[MAX_EVENTS];
static size_t event_count;
static int events_dropped;
/* on_trace calls on the GUI thread, so an off-thread one adds no timed FAIL */
static int gui_traces;
static cookie_rec cookies[MAX_COOKIES];
static size_t cookie_count;
static int cookies_dropped;
static hts_browser_login_id used_ids[MAX_IDS];
static size_t used_count;
/* Ended sessions, never emptied: no event may name one again. */
static hts_browser_login_id ended_ids[MAX_IDS];
static int ended_told[MAX_IDS];
static size_t ended_count;

static const engine *eng;
static const hts_browser_login_api *api;
static const hts_browser_login_test_api *tapi;
static blsuite_host_loop_fn host_loop;
static void *host_ctx;
static const blsuite_options *opt;
static bl_tid gui;
static char scratch[1024];
static jnode *ready;
static char *automation;
static char cur_case[64];

/* What the suite's own trace handler does, per case. */
static struct {
  int probe_armed; /* try open() from the next on_trace */
  int probed, probe_result;
  int busy_armed;       /* try each pumping call from the next session trace */
  int busy_not_open;    /* ... other than an OPEN one */
  int32_t busy[5];      /* run, cookies, forget, configure, screenshot */
  const char *crash_on; /* crash_renderer() at NAV_DONE of this path */
  int32_t crash_result; /* the helper reads it, so under the lock */
  const void *ctx;      /* the trace_ctx of the last configure() */
  int stale;            /* on_trace calls with another ctx */
} th;

static hts_browser_login_test_config config;

/* Result lines queue here, so none is reported inside a callback or under the
   lock. */
typedef struct pending_line {
  blsuite_verdict verdict;
  int line;
  char case_name[64];
  char text[1200];
} pending_line;

#define MAX_PENDING 256
static pending_line pending[MAX_PENDING];
static size_t pending_count;
static int pending_dropped, failures, skips;

static const char *verdict_name(blsuite_verdict v) {
  switch (v) {
  case BLSUITE_FAIL:
    return "FAIL";
  case BLSUITE_SKIP:
    return "SKIP";
  case BLSUITE_NOTE:
    return "NOTE";
  case BLSUITE_PASS:
    return "PASS";
  }
  return "?";
}

static void deliver_line(blsuite_verdict verdict, const char *case_name,
                         const char *text, int line) {
  if (opt->report != NULL) {
    opt->report(opt->report_ctx, verdict, case_name, text, line);
  } else if (line > 0) {
    printf("%s %s: %s [blsuite.c:%d]\n", verdict_name(verdict), case_name, text,
           line);
    fflush(stdout);
  } else {
    printf("%s %s: %s\n", verdict_name(verdict), case_name, text);
    fflush(stdout);
  }
}

/* Reports the queued lines. Only the suite's own code calls it, on the
   thread that called blsuite_run(), outside any callback. */
static void flush_reports(void) {
  pending_line p;

  for (;;) {
    report_lock();
    if (pending_count == 0) {
      report_unlock();
      return;
    }
    p = pending[0];
    memmove(pending, pending + 1, --pending_count * sizeof(pending[0]));
    report_unlock();
    deliver_line(p.verdict, p.case_name, p.text, p.line);
  }
}

static void emit(blsuite_verdict verdict, int line, const char *fmt, va_list ap)
    BL_PRINTF(3, 0);
static int check_at(int line, int ok, const char *fmt, ...) BL_PRINTF(3, 4);
static void say_at(int line, blsuite_verdict verdict, const char *fmt, ...)
    BL_PRINTF(3, 4);

/* How many FAIL lines so far? */
static int failure_count(void) {
  int n;

  report_lock();
  n = failures;
  report_unlock();
  return n;
}

static void emit(blsuite_verdict verdict, int line, const char *fmt,
                 va_list ap) {
  char text[1200];

  vsnprintf(text, sizeof(text), fmt, ap);
  report_lock();
  if (verdict == BLSUITE_FAIL)
    failures++;
  else if (verdict == BLSUITE_SKIP)
    skips++;
  if (pending_count < MAX_PENDING) {
    pending_line *p = &pending[pending_count++];

    p->verdict = verdict;
    p->line = line;
    copy(p->case_name, sizeof(p->case_name), cur_case);
    copy(p->text, sizeof(p->text), text);
  } else {
    pending_dropped++;
  }
  report_unlock();
}

static int check_at(int line, int ok, const char *fmt, ...) {
  va_list ap;

  if (ok)
    return 1;
  va_start(ap, fmt);
  emit(BLSUITE_FAIL, line, fmt, ap);
  va_end(ap);
  return 0;
}

static void say_at(int line, blsuite_verdict verdict, const char *fmt, ...) {
  va_list ap;

  va_start(ap, fmt);
  emit(verdict, line, fmt, ap);
  va_end(ap);
}

#define check(ok, ...) check_at(__LINE__, (ok) != 0, __VA_ARGS__)
#define fail(...) check_at(__LINE__, 0, __VA_ARGS__)
#define skip(...) say_at(__LINE__, BLSUITE_SKIP, __VA_ARGS__)
#define note(...) say_at(__LINE__, BLSUITE_NOTE, __VA_ARGS__)

/* Starts case NAME, after reporting the lines of the last one. */
static void set_case(const char *name) {
  int ev, ck;

  lock();
  ev = events_dropped;
  ck = cookies_dropped;
  events_dropped = cookies_dropped = 0;
  unlock();
  /* The case that filled a log fails, not the cases after it. */
  check(ev == 0 && ck == 0,
        "the suite's logs overflowed: %d event(s) and %d cookie(s) dropped", ev,
        ck);
  flush_reports();
  report_lock();
  copy(cur_case, sizeof(cur_case), name);
  report_unlock();
}

static const char *result_name(int32_t r) {
  static const char *const names[] = {"NONE",
                                      "DONE_BUTTON",
                                      "DONE_WINDOW",
                                      "DONE_HOST",
                                      "DISCARDED",
                                      "OK",
                                      "6",
                                      "7",
                                      "8",
                                      "9",
                                      "BAD_REQUEST",
                                      "NO_RUNTIME",
                                      "NO_APARTMENT",
                                      "NO_WINDOW",
                                      "NO_BROWSER",
                                      "BROWSER_GONE",
                                      "BUSY",
                                      "NO_SESSION",
                                      "TOO_SMALL",
                                      "UNSUPPORTED",
                                      "DEFERRED"};

  return r >= 0 && r <= 20 ? names[r] : "?";
}

/* Does RESULT say UNSUPPORTED? Inside the engine's row that is a SKIP, and
   outside it a FAIL. */
static int unsupported_at(int line, const char *call, int32_t result) {
  const char *const *p;

  if (result != HTS_BL_RESULT_UNSUPPORTED)
    return 0;
  for (p = eng->unsupported; *p != NULL; p++)
    if (strcmp(*p, call) == 0) {
      say_at(line, BLSUITE_SKIP, "%s answered UNSUPPORTED, allowed for %s",
             call, eng->name);
      return 1;
    }
  check_at(line, 0,
           "%s answered UNSUPPORTED outside the %s row of allowed skips", call,
           eng->name);
  return 1;
}

#define unsupported(call, result) unsupported_at(__LINE__, call, result)

/* Does the engine's row of allowed skips name CASE_NAME? */
static int engine_skips(const char *case_name) {
  const char *const *p;

  for (p = eng->unsupported; *p != NULL; p++)
    if (strcmp(*p, case_name) == 0)
      return 1;
  return 0;
}

/* The cases a host may leave out. */
static const char *const host_skippable[] = {"popup", NULL};

/* Does the host leave out CASE_NAME? Reports it as a NOTE if so. */
static int host_skips(const char *case_name) {
  const char *const *p;

  for (p = opt->skip_cases; p != NULL && *p != NULL; p++)
    if (strcmp(*p, case_name) == 0) {
      note("left out, as the host asked");
      return 1;
    }
  return 0;
}

/* forget() may also leave the folder for later. */
static int forget_ok(int32_t r) {
  return r == HTS_BL_RESULT_OK || r == HTS_BL_RESULT_DEFERRED;
}

/* Is URL's path PATH, with any query? */
static int url_path_is(const char *url, const char *path) {
  const char *p = strstr(url, "://");
  size_t n = strlen(path);

  if (p == NULL || (p = strchr(p + 3, '/')) == NULL)
    return 0;
  return strncmp(p, path, n) == 0 && (p[n] == '\0' || p[n] == '?');
}

static void record(int kind, hts_browser_login_id id, int32_t code,
                   int32_t status, const char *text, const char *text2) {
  event *e;

  lock();
  if (event_count < MAX_EVENTS) {
    e = &events[event_count++];
    memset(e, 0, sizeof(*e));
    e->kind = kind;
    e->id = id;
    e->on_gui = same_tid(self_tid(), gui);
    e->code = code;
    e->status = status;
    copy(e->text, sizeof(e->text), text);
    copy(e->text2, sizeof(e->text2), text2);
  } else {
    events_dropped++;
  }
  unlock();
}

/* Empties the logs, so one case filling them cannot starve the next. */
static void log_clear(void) {
  lock();
  event_count = 0;
  cookie_count = 0;
  unlock();
}

/* Did session ID end? Fails once per id, since ids are never reused. */
static int ended_hit(const char *what, hts_browser_login_id id) {
  size_t i;
  int hit = 0, tell = 0;

  lock();
  for (i = 0; i < ended_count && id != 0 && !hit; i++)
    if (ended_ids[i] == id) {
      hit = 1;
      tell = !ended_told[i];
      ended_told[i] = 1;
    }
  unlock();
  if (tell)
    check(0, "%s came for session %llu after its on_finished", what,
          (unsigned long long) id);
  return hit;
}

/* An on_open with an ended id starts a new session under a reused id. */
static void ended_set(hts_browser_login_id id, int ended) {
  size_t i;

  lock();
  for (i = 0; i < ended_count && ended_ids[i] != id; i++)
    continue;
  if (ended && i == ended_count && ended_count < MAX_IDS) {
    ended_told[ended_count] = 0;
    ended_ids[ended_count++] = id;
  } else if (!ended && i < ended_count) {
    ended_ids[i] = ended_ids[--ended_count];
    ended_told[i] = ended_told[ended_count];
  }
  unlock();
}

struct helper;

/* One session as the suite sees it. The helper thread reads id and finished,
   so every write to them takes the lock. */
typedef struct sess {
  hts_browser_login_id id;
  int32_t result;
  int finished, opened;
  int id_reused;
  int self_close_on_open; /* close(DISCARD) from on_open */
  int closed_in_callback_ended_early;
  int cookie_budget, page_budget; /* above 0: answer 0 once this many came */
  int cookies_taken, pages_taken;
  int close_blocked;
  int early;             /* a callback came before on_open */
  int in_callback;       /* the depth of this session's callbacks */
  int overlapped;        /* a callback ran inside another one */
  int close_on_page;     /* close(DISCARD) from the first on_page */
  const char *url;       /* the first page, or NULL */
  const char *want_size; /* the window-size on_info wants, or NULL */
  int unconfigured;      /* opened after configure(NULL): no trace, no UA */
  int crash_expected;    /* renderer-crash on_info may come */
  hts_browser_login_id wrong_finish_id; /* on_finished came with this id */
  int refused;   /* its open() or run() was refused: no callback may come */
  int callbacks; /* how many callbacks named it */
  void (*on_open_hook)(struct sess *);
  void (*on_finished_hook)(struct sess *);
  struct helper *helper;
} sess;

/* Each open() or run() passes its sess as a ticket number never given
   twice, so a late callback cannot reach a sess now at the same address. */
#define MAX_TICKETS 4096

static struct {
  sess *s;
  hts_browser_login_id id;
  int ended, told;
} tickets[MAX_TICKETS];

static size_t ticket_count;

static void *ticket_new(sess *s) {
  size_t n;

  lock();
  n = ticket_count < MAX_TICKETS ? ticket_count++ : MAX_TICKETS - 1;
  memset(&tickets[n], 0, sizeof(tickets[n]));
  tickets[n].s = s;
  unlock();
  return (void *) (uintptr_t) (n + 1);
}

/* The sess ticket CTX names, or NULL once its session ended. */
static sess *ticket_sess(void *ctx, const char *what) {
  uintptr_t n = (uintptr_t) ctx;
  sess *s = NULL;
  hts_browser_login_id id = 0;
  int known, tell = 0;

  lock();
  known = n != 0 && n <= ticket_count;
  if (known && tickets[n - 1].ended) {
    tell = !tickets[n - 1].told;
    tickets[n - 1].told = 1;
    id = tickets[n - 1].id;
  } else if (known) {
    s = tickets[n - 1].s;
  }
  unlock();
  check(known, "%s came with a ctx that no open() or run() passed", what);
  if (tell)
    check(0, "%s came for session %llu after its on_finished", what,
          (unsigned long long) id);
  return s;
}

static void ticket_set(void *ctx, hts_browser_login_id id, int ended) {
  uintptr_t n = (uintptr_t) ctx;

  lock();
  if (n != 0 && n <= ticket_count) {
    tickets[n - 1].id = id;
    tickets[n - 1].ended = ended;
  }
  unlock();
}

/* A refused open() or run() has no session, so no callback may name it. */
static void cb_count(sess *s, const char *cb) {
  int refused;

  lock();
  refused = s->refused;
  s->callbacks++;
  unlock();
  check(!refused, "%s came for an open() or run() that was refused", cb);
}

/* Every callback with a session enters and leaves through these two. */
static void cb_enter(sess *s, const char *cb) {
  cb_count(s, cb);
  if (s->in_callback++ > 0)
    s->overlapped = 1;
}

static void cb_leave(sess *s) { s->in_callback--; }

static void HTS_BL_CALL cb_open(void *ctx, hts_browser_login_id id) {
  sess *s = ticket_sess(ctx, "on_open");
  size_t i;
  int ended_early;

  if (s == NULL)
    return;
  ticket_set(ctx, id, 0);
  if (ended_hit("on_open", id))
    ended_set(id, 0);
  cb_enter(s, "on_open");
  record(K_OPEN, id, 0, 0, NULL, NULL);
  lock();
  for (i = 0; i < used_count; i++)
    if (used_ids[i] == id)
      s->id_reused = 1;
  if (used_count < MAX_IDS)
    used_ids[used_count++] = id;
  s->id = id;
  s->opened = 1;
  unlock();
  if (s->on_open_hook != NULL)
    s->on_open_hook(s);
  if (s->self_close_on_open) {
    api->close(id, HTS_BL_CLOSE_DISCARD);
    lock();
    ended_early = s->finished;
    unlock();
    if (ended_early)
      s->closed_in_callback_ended_early = 1;
  }
  cb_leave(s);
}

static void HTS_BL_CALL cb_help(void *ctx, hts_browser_login_id id) {
  sess *s = ticket_sess(ctx, "on_help");

  if (s == NULL || ended_hit("on_help", id))
    return;
  cb_count(s, "on_help");
  record(K_HELP, id, 0, 0, NULL, NULL);
}

static void HTS_BL_CALL cb_clear(void *ctx, hts_browser_login_id id,
                                 const hts_browser_login_cookie *const *c,
                                 size_t n) {
  sess *s = ticket_sess(ctx, "on_clear");

  if (s == NULL || ended_hit("on_clear", id))
    return;
  cb_count(s, "on_clear");
  (void) c;
  record(K_CLEAR, id, (int32_t) n, 0, NULL, NULL);
}

static void HTS_BL_CALL cb_info(void *ctx, const char *key, const char *value) {
  sess *s = ticket_sess(ctx, "on_info");

  if (s == NULL)
    return;
  cb_enter(s, "on_info");
  s->early |= !s->opened;
  record(K_INFO, s->id, 0, 0, key, value);
  cb_leave(s);
}

static int32_t HTS_BL_CALL cb_page(void *ctx, const char *site) {
  sess *s = ticket_sess(ctx, "on_page");
  int32_t more;

  if (s == NULL)
    return 0;
  cb_enter(s, "on_page");
  s->early |= !s->opened;
  record(K_PAGE, s->id, 0, 0, site, NULL);
  if (s->close_on_page && s->pages_taken == 0)
    api->close(s->id, HTS_BL_CLOSE_DISCARD);
  s->pages_taken++;
  more = s->page_budget <= 0 || s->pages_taken < s->page_budget;
  cb_leave(s);
  return more;
}

/* Copies cookie C, seen by session ID, into the cookie log. */
static void log_cookie(hts_browser_login_id id,
                       const hts_browser_login_cookie *c) {
  lock();
  if (cookie_count < MAX_COOKIES) {
    cookie_rec *r = &cookies[cookie_count++];

    memset(r, 0, sizeof(*r));
    r->id = id;
    r->on_gui = same_tid(self_tid(), gui);
    r->size = c->size;
    copy(r->name, sizeof(r->name), c->name);
    copy(r->value, sizeof(r->value), c->value);
    copy(r->domain, sizeof(r->domain), c->domain);
    copy(r->path, sizeof(r->path), c->path);
    r->secure = c->secure;
    r->http_only = c->http_only;
    r->host_only = c->host_only;
    r->same_site = c->same_site;
    r->reserved = c->reserved;
    r->expires = c->expires;
  } else {
    cookies_dropped++;
  }
  unlock();
}

static int32_t HTS_BL_CALL cb_cookie(void *ctx,
                                     const hts_browser_login_cookie *c) {
  sess *s = ticket_sess(ctx, "on_cookie");
  int32_t more;

  if (s == NULL)
    return 0;
  cb_enter(s, "on_cookie");
  s->early |= !s->opened;
  record(K_COOKIE, s->id, 0, 0, c->name, c->value);
  log_cookie(s->id, c);
  s->cookies_taken++;
  more = s->cookie_budget <= 0 || s->cookies_taken < s->cookie_budget;
  cb_leave(s);
  return more;
}

static void HTS_BL_CALL cb_finished(void *ctx, hts_browser_login_id id,
                                    int32_t result) {
  sess *s;

  /* A repeated on_finished may come once its sess is gone, so it touches
     nothing. */
  if (ended_hit("on_finished", id) ||
      (s = ticket_sess(ctx, "on_finished")) == NULL)
    return;
  ticket_set(ctx, id, 1);
  cb_enter(s, "on_finished");
  s->early |= !s->opened;
  record(K_FINISHED, id, result, 0, NULL, NULL);
  ended_set(id, 1);
  lock();
  if (s->id != 0 && id != s->id)
    s->wrong_finish_id = id;
  if (s->id == 0)
    s->id = id;
  s->result = result;
  s->finished++;
  unlock();
  if (s->on_finished_hook != NULL)
    s->on_finished_hook(s);
  cb_leave(s);
}

static void request_init(hts_browser_login_request *req, sess *s, int32_t mode,
                         const char *profile, const char *url) {
  memset(req, 0, sizeof(*req));
  req->size = sizeof(*req);
  req->profile_mode = mode;
  req->profile = profile;
  req->url = url;
  req->ctx = s;
  req->on_open = cb_open;
  req->on_help = cb_help;
  req->on_clear = cb_clear;
  req->on_page = cb_page;
  req->on_info = cb_info;
  req->on_cookie = cb_cookie;
  req->on_finished = cb_finished;
  s->url = url;
}

/* A sess that a refused open() or run() may name forever, so never on the
   stack: each call gives a zeroed one of its own. */
static sess *refusable(void) {
  static sess pool[64];
  static size_t used;
  sess *s = &pool[used < 63 ? used++ : 63];

  memset(s, 0, sizeof(*s));
  return s;
}

static int callbacks_of(sess *s) {
  int n;

  lock();
  n = s->callbacks;
  unlock();
  return n;
}

static int gui_traces_so_far(void) {
  int n;

  lock();
  n = gui_traces;
  unlock();
  return n;
}

/* Marks S refused. S had BEFORE callbacks, and the GUI thread TRACED traces,
   when the refused call began. */
static void refused_call(sess *s, const char *call, int32_t r, int before,
                         int traced) {
  int n;

  lock();
  s->refused = 1;
  n = s->callbacks - before;
  unlock();
  check(n == 0, "%s refused %s made %d callback(s)", call, result_name(r), n);
  check(gui_traces_so_far() == traced, "%s refused %s called on_trace", call,
        result_name(r));
}

/* open() and run() with a fresh ticket as ctx, so REQ keeps its sess. */
static hts_browser_login_id bl_open(hts_browser_login_request *req,
                                    int32_t *result) {
  void *ctx = req->ctx;
  hts_browser_login_id id;

  req->ctx = ticket_new(ctx);
  id = api->open(req, result);
  req->ctx = ctx;
  return id;
}

static int32_t bl_run(hts_browser_login_request *req) {
  void *ctx = req->ctx;
  int32_t r;

  req->ctx = ticket_new(ctx);
  r = api->run(req);
  req->ctx = ctx;
  return r;
}

static hts_browser_login_id open_req(hts_browser_login_request *req,
                                     int32_t *result) {
  int before = callbacks_of(req->ctx);
  int traced = gui_traces_so_far();
  hts_browser_login_id id = bl_open(req, result);

  if (id == 0)
    refused_call(req->ctx, "an open()",
                 result != NULL ? *result : HTS_BL_RESULT_NONE, before, traced);
  return id;
}

/* The cookies() call that runs now: its number, on_cookie and ctx. */
static struct {
  uintptr_t live, last;
  hts_browser_login_cookie_fn fn;
  void *ctx;
  int calls;
} ck;

/* Each cookies() call has its own number as ctx, so a late call shows. */
static int32_t HTS_BL_CALL ck_relay(void *ctx,
                                    const hts_browser_login_cookie *c) {
  int live;

  lock();
  live = ck.live != 0 && (uintptr_t) ctx == ck.live;
  ck.calls += live;
  unlock();
  if (!live)
    check(0, "cookies(): an on_cookie call came after it returned");
  return live ? ck.fn(ck.ctx, c) : 0;
}

/* Every cookies() goes through here: no on_cookie may come once it returns,
   whatever the result, and a refused one calls nothing. */
static int32_t cookies_call(const char *profile, int32_t mode,
                            hts_browser_login_cookie_fn fn, void *ctx) {
  uintptr_t outer = ck.live;
  hts_browser_login_cookie_fn outer_fn = ck.fn;
  void *outer_ctx = ck.ctx;
  int outer_calls = ck.calls, n;
  int32_t r;

  /* cb_cookie reads its ctx as a ticket. */
  if (fn == cb_cookie)
    ctx = ticket_new(ctx);
  lock();
  ck.live = ++ck.last;
  ck.fn = fn;
  ck.ctx = ctx;
  ck.calls = 0;
  unlock();
  r = api->cookies(profile, mode, fn != NULL ? ck_relay : NULL,
                   (void *) ck.live);
  lock();
  n = ck.calls;
  ck.live = outer;
  ck.fn = outer_fn;
  ck.ctx = outer_ctx;
  ck.calls = outer_calls;
  unlock();
  if (r == HTS_BL_RESULT_BAD_REQUEST || r == HTS_BL_RESULT_NO_RUNTIME ||
      r == HTS_BL_RESULT_BUSY)
    check(n == 0, "a cookies() refused %s made %d callback(s)", result_name(r),
          n);
  return r;
}

/* A run() answering a refusal had no session, so it called nothing. */
static int32_t run_req(hts_browser_login_request *req) {
  int before = callbacks_of(req->ctx);
  int traced = gui_traces_so_far();
  int32_t r = bl_run(req);

  if (r == HTS_BL_RESULT_BAD_REQUEST || r == HTS_BL_RESULT_NO_RUNTIME ||
      r == HTS_BL_RESULT_BUSY)
    refused_call(req->ctx, "a run()", r, before, traced);
  return r;
}

/* The most consecutive navigation traces of one session the suite logs, so a
   looping session cannot fill the log. */
#define MAX_NAV_TRACES 512

static void HTS_BL_CALL cb_trace(void *ctx, hts_browser_login_id id, int32_t ev,
                                 const char *url, int32_t status,
                                 const char *detail) {
  static hts_browser_login_id nav_id;
  static size_t nav_count;
  int noisy = ev == HTS_BL_EV_NAV_START || ev == HTS_BL_EV_NAV_DONE ||
              ev == HTS_BL_EV_COOKIE;
  int late = ended_hit("a trace", id);

  lock();
  if (ctx != th.ctx)
    th.stale++;
  if (same_tid(self_tid(), gui))
    gui_traces++;
  if (noisy && id != nav_id) {
    nav_id = id;
    nav_count = 0;
  }
  if (noisy && ++nav_count > MAX_NAV_TRACES) {
    events_dropped++;
    noisy = -1;
  }
  unlock();
  if (noisy != -1 && !late)
    record(K_TRACE, id, ev, status, url, detail);
  if (th.probe_armed && !th.probed) {
    hts_browser_login_request req;
    int32_t r = HTS_BL_RESULT_NONE;
    hts_browser_login_id nid;

    th.probed = 1;
    request_init(&req, refusable(), HTS_BL_PROFILE_MEMORY, "bl-probe", NULL);
    nid = open_req(&req, &r);
    th.probe_result = nid == 0 ? r : -1;
    if (nid != 0)
      api->close(nid, HTS_BL_CLOSE_DISCARD);
  }
  if (th.busy_armed && id != 0 && (!th.busy_not_open || ev != HTS_BL_EV_OPEN)) {
    hts_browser_login_request req;
    sess *tb = refusable();

    th.busy_armed = 0;
    tb->self_close_on_open = 1;
    request_init(&req, tb, HTS_BL_PROFILE_MEMORY, "bl-re-x", NULL);
    th.busy[0] = run_req(&req);
    th.busy[1] =
        cookies_call("bl-re", HTS_BL_PROFILE_MEMORY, cb_cookie, refusable());
    th.busy[2] = api->forget("bl-re-other", HTS_BL_PROFILE_MEMORY, 0);
    th.busy[3] = tapi->configure(&config);
    th.busy[4] = tapi->screenshot(id, "unused.png");
  }
  if (th.crash_on != NULL && ev == HTS_BL_EV_NAV_DONE &&
      (status == 200 || status == -1) && url != NULL &&
      url_path_is(url, th.crash_on)) {
    int32_t r;

    th.crash_on = NULL;
    r = tapi->crash_renderer(id);
    lock();
    th.crash_result = r;
    unlock();
  }
}

/* Two trace contexts, so a trace with the one before the last configure()
   shows. */
static int trace_ctxs[2];
static int trace_gen;

/* Configures the backend: done_url_prefix DONE, accept_language LANG,
   force_absent ABSENT, and a fixed web view of WIDTH x HEIGHT. The strings
   are scribbled over once configure() returns, since it must copy them. */
static int32_t configure_sized(const char *done, const char *lang, int absent,
                               int32_t width, int32_t height) {
  static char done_buf[600], lang_buf[64], ua_buf[64];
  int32_t r;

  copy(done_buf, sizeof(done_buf), done != NULL ? done : "");
  copy(lang_buf, sizeof(lang_buf), lang != NULL ? lang : "");
  copy(ua_buf, sizeof(ua_buf), SUITE_UA);
  memset(&config, 0, sizeof(config));
  config.size = sizeof(config);
  config.on_trace = cb_trace;
  config.trace_ctx = &trace_ctxs[trace_gen++ % 2];
  config.force_absent = absent;
  config.automation_script = automation;
  config.done_url_prefix = done != NULL ? done_buf : NULL;
  config.accept_language = lang != NULL ? lang_buf : NULL;
  config.user_agent = ua_buf;
  config.width = width;
  config.height = height;
  lock();
  th.ctx = config.trace_ctx;
  unlock();
  r = tapi->configure(&config);
  memset(done_buf, 'Z', strlen(done_buf));
  memset(lang_buf, 'Z', strlen(lang_buf));
  memset(ua_buf, 'Z', strlen(ua_buf));
  if (r != HTS_BL_RESULT_OK &&
      !unsupported(lang != NULL ? "accept_language" : "configure", r))
    fail("configure() answered %s", result_name(r));
  return r;
}

/* This size fits a 768 px tall runner screen, bars included. */
static int32_t configure(const char *done, const char *lang, int absent) {
  return configure_sized(done, lang, absent, 640, 400);
}

static const char *ready_str(const char *key) {
  const char *v = jstr(ready, key);

  return v != NULL ? v : "";
}

static void url_of(char *out, size_t size, const char *base, const char *path) {
  snprintf(out, size, "%s%s", ready_str(base), path);
}

/* The host part of a ready URL such as https_bl. */
static void host_of(char *out, size_t size, const char *base) {
  const char *p = strstr(ready_str(base), "://");
  size_t n;

  out[0] = '\0';
  if (p == NULL)
    return;
  p += 3;
  n = strcspn(p, ":/");
  if (n < size) {
    memcpy(out, p, n);
    out[n] = '\0';
  }
}

/* A redirect's NAV_DONE is not the page's load. */
static int saw_nav_done(hts_browser_login_id id, const char *path) {
  size_t i;
  int found = 0;

  lock();
  for (i = 0; i < event_count && !found; i++)
    found = events[i].kind == K_TRACE && events[i].code == HTS_BL_EV_NAV_DONE &&
            (events[i].status < 300 || events[i].status > 399) &&
            events[i].id == id && url_path_is(events[i].text, path);
  unlock();
  return found;
}

/* Names the NAV_DONE that saw_nav_done() accepted, for a failure message. */
static void nav_done_text(hts_browser_login_id id, const char *path, char *out,
                          size_t size) {
  size_t i;

  snprintf(out, size, "no NAV_DONE of %s", path);
  lock();
  for (i = 0; i < event_count; i++)
    if (events[i].kind == K_TRACE && events[i].code == HTS_BL_EV_NAV_DONE &&
        (events[i].status < 300 || events[i].status > 399) &&
        events[i].id == id && url_path_is(events[i].text, path)) {
      snprintf(out, size, "NAV_DONE %s status %d", events[i].text,
               (int) events[i].status);
      break;
    }
  unlock();
}

static int saw_trace(hts_browser_login_id id, int32_t ev) {
  size_t i;
  int found = 0;

  lock();
  for (i = 0; i < event_count && !found; i++)
    found =
        events[i].kind == K_TRACE && events[i].code == ev && events[i].id == id;
  unlock();
  return found;
}

/* Kills the host's child processes, as a browser crash would. Returns how
   many died. */
static int kill_children(void) {
  int killed = 0;
#if defined(_WIN32)
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  PROCESSENTRY32 pe;
  DWORD me = GetCurrentProcessId();

  pe.dwSize = sizeof(pe);
  if (snap != INVALID_HANDLE_VALUE && Process32First(snap, &pe)) {
    do {
      if (pe.th32ParentProcessID == me) {
        HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);

        if (h != NULL) {
          killed += TerminateProcess(h, 1) ? 1 : 0;
          CloseHandle(h);
        }
      }
    } while (Process32Next(snap, &pe));
  }
  if (snap != INVALID_HANDLE_VALUE)
    CloseHandle(snap);
#elif defined(__APPLE__)
  /* Pid 0 is never a child, so the zeroed tail ends the list. */
  pid_t kids[512];
  size_t i;

  memset(kids, 0, sizeof(kids));
  if (proc_listchildpids(getpid(), kids, (int) sizeof(kids)) > 0)
    for (i = 0; i < sizeof(kids) / sizeof(kids[0]); i++)
      if (kids[i] > 0)
        killed += kill(kids[i], SIGKILL) == 0 ? 1 : 0;
#else
  DIR *d = opendir("/proc");
  struct dirent *e;

  while (d != NULL && (e = readdir(d)) != NULL) {
    char path[300], buf[512], *rp;
    FILE *f;
    int ppid = 0;

    if (e->d_name[0] < '0' || e->d_name[0] > '9')
      continue;
    snprintf(path, sizeof(path), "/proc/%s/stat", e->d_name);
    f = fopen(path, "r");
    if (f == NULL)
      continue;
    if (fgets(buf, sizeof(buf), f) != NULL && (rp = strrchr(buf, ')')) != NULL)
      sscanf(rp + 2, "%*c %d", &ppid);
    fclose(f);
    if (ppid == (int) getpid())
      killed += kill(atoi(e->d_name), SIGKILL) == 0 ? 1 : 0;
  }
  if (d != NULL)
    closedir(d);
  if (access("/proc/self/stat", R_OK) != 0) {
    /* Kill after pclose(), so the popen shell is not counted. */
    FILE *ps = popen("ps -A -o pid= -o ppid=", "r");
    int pid, parent, kids[512];
    size_t i, n = 0;

    while (ps != NULL && n < sizeof(kids) / sizeof(kids[0]) &&
           fscanf(ps, "%d %d", &pid, &parent) == 2)
      if (pid > 0 && parent == (int) getpid())
        kids[n++] = pid;
    if (ps != NULL)
      pclose(ps);
    for (i = 0; i < n; i++)
      killed += kill(kids[i], SIGKILL) == 0 ? 1 : 0;
  }
#endif
  return killed;
}

/* What the helper thread does once the session's page loads. */
enum { ACT_NONE, ACT_CLOSE, ACT_KILL, ACT_WAIT_CRASH, ACT_WAIT_STORAGE };

/* The other thread each session gets: it acts on a page load when asked, and
   closes a session that outlives the engine's session_ms. */
typedef struct helper {
  sess *s;
  int action;
  const char *path;   /* the NAV_DONE of this path triggers the action */
  int32_t close_mode; /* ACT_CLOSE: HTS_BL_CLOSE_* */
  uint32_t delay_ms;  /* ACT_CLOSE: wait this long after the trigger */
  int acted, killed, timed_out;
  int close_returned; /* read by the GUI thread, so under the lock */
} helper;

static void helper_main(void *arg) {
  helper *h = arg;
  hts_browser_login_id id = 0;
  int finished = 0;
  /* A clock, not a count of sleeps: sleeps overrun 4x on a macOS runner. */
  const uint64_t deadline = mono_ms() + eng->session_ms;
  uint64_t act_at = 0;

  while (mono_ms() < deadline) {
    lock();
    id = h->s->id;
    finished = h->s->finished;
    unlock();
    if (finished)
      return;
    if (h->action != ACT_NONE && !h->acted && id != 0 &&
        saw_nav_done(id, h->path)) {
      int ready_to_act = 1;

      if (h->action == ACT_CLOSE && act_at == 0)
        act_at = mono_ms() + h->delay_ms;
      if (h->action == ACT_CLOSE && mono_ms() < act_at) {
        ready_to_act = 0;
      } else if (h->action == ACT_WAIT_CRASH) {
        int32_t cr;

        lock();
        cr = th.crash_result;
        unlock();
        ready_to_act =
            cr != HTS_BL_RESULT_NONE &&
            (cr != HTS_BL_RESULT_OK || saw_trace(id, HTS_BL_EV_RENDERER_CRASH));
        if (ready_to_act)
          sleep_ms(100);
      } else if (h->action == ACT_WAIT_STORAGE) {
        jnode *st = server_json("/state");
        const jnode *seen = jget(st, "storage_seen");

        ready_to_act = seen != NULL && seen->type == J_OBJ;
        jfree(st);
      }
      if (ready_to_act) {
        if (h->action == ACT_KILL) {
          h->killed = kill_children();
        } else {
          api->close(id, h->close_mode);
          lock();
          h->close_returned = 1;
          unlock();
        }
        h->acted = 1;
      }
    }
    sleep_ms(10);
  }
  lock();
  finished = h->s->finished;
  unlock();
  if (id != 0 && !finished) {
    h->timed_out = 1;
    api->close(id, HTS_BL_CLOSE_DISCARD);
  }
}

/* An on_finished hook: did the helper's close() return before the session
   ended? close() posts and never blocks, so it must have. */
static void wait_close_returned(sess *s) {
  int i, done = 0;

  for (i = 0; i < 200 && !done; i++) {
    lock();
    done = s->helper->close_returned;
    unlock();
    if (!done)
      sleep_ms(10);
  }
  s->close_blocked = !done;
}

/* The server listens on these six origins. */
static const char *const origins[] = {"http",           "https",
                                      "http_localhost", "https_localhost",
                                      "http_bl",        "https_bl"};

static int is_origin(const char *site) {
  size_t i;

  for (i = 0; i < sizeof(origins) / sizeof(origins[0]); i++)
    if (strcmp(site, ready_str(origins[i])) == 0)
      return 1;
  return 0;
}

static int count_kind(hts_browser_login_id id, int kind, const char *text) {
  size_t i;
  int n = 0;

  lock();
  for (i = 0; i < event_count; i++)
    if (events[i].id == id && events[i].kind == kind &&
        (text == NULL || strcmp(events[i].text, text) == 0))
      n++;
  unlock();
  return n;
}

/* The value of the session's on_info KEY, or "". */
static void info_value(hts_browser_login_id id, const char *key, char *out,
                       size_t size) {
  size_t i;

  copy(out, size, "");
  lock();
  for (i = 0; i < event_count; i++)
    if (events[i].id == id && events[i].kind == K_INFO &&
        strcmp(events[i].text, key) == 0)
      copy(out, size, events[i].text2);
  unlock();
}

/* The on_info keys every session reports at its end. */
static const char *const end_keys[] = {"user-agent", "final-url",
                                       "window-size"};

/* Where event E ranks in the end sequence: on_page 1, an end on_info key 2,
   on_cookie 3 and on_finished 4. Any other event ranks 0. */
static int end_rank(const event *e) {
  size_t j;

  switch (e->kind) {
  case K_PAGE:
    return 1;
  case K_INFO:
    for (j = 0; j < sizeof(end_keys) / sizeof(end_keys[0]); j++)
      if (strcmp(e->text, end_keys[j]) == 0)
        return 2;
    return 0;
  case K_COOKIE:
    return 3;
  case K_FINISHED:
    return 4;
  default:
    return 0;
  }
}

/* Checks every rule a session's callbacks must keep. */
static void check_session(const sess *s, int32_t run_result) {
  size_t i, j;
  int rank = 0, off_gui = 0, close_traced = 0, open_traced = 0;
  int nav_started = 0, finished_seen = 0, after_finish = 0, bad_order = 0;
  int bad_kind = 0, bad_rank = 0, bad_status = 0, interleaved = 0;
  int32_t status_seen = 0;
  size_t end_start = 0, end_stop = 0;
  char bad_site[600] = "", twice[600] = "", value[600];

  check(s->finished == 1, "exactly one on_finished per session: got %d",
        s->finished);
  check(run_result == s->result, "run() returned %s but on_finished got %s",
        result_name(run_result), result_name(s->result));
  check(s->result != HTS_BL_RESULT_NONE, "a session ended with RESULT_NONE");
  check(s->id != 0 && !s->id_reused, "session id %llu is zero or was reused",
        (unsigned long long) s->id);
  check(s->wrong_finish_id == 0, "on_finished came with id %llu, not %llu",
        (unsigned long long) s->wrong_finish_id, (unsigned long long) s->id);
  check(!s->early, "a callback came before on_open");
  check(!s->overlapped,
        "a callback of the session ran inside another of its callbacks");
  /* Collect under the lock, then report. */
  lock();
  for (i = 0; i < event_count; i++) {
    const event *e = &events[i];
    int r;

    if (e->id != s->id)
      continue;
    if (!e->on_gui)
      off_gui++;
    if (e->kind == K_TRACE) {
      if (finished_seen)
        after_finish++;
      close_traced |= e->code == HTS_BL_EV_CLOSE && e->status == s->result;
      open_traced |= e->code == HTS_BL_EV_OPEN;
      nav_started |= e->code == HTS_BL_EV_NAV_START;
      if (e->code == HTS_BL_EV_NAV_DONE && e->status != -1 &&
          (e->status < 100 || e->status > 599)) {
        bad_status++;
        status_seen = e->status;
      }
      continue;
    }
    if (finished_seen)
      after_finish++;
    finished_seen |= e->kind == K_FINISHED;
    r = end_rank(e);
    if (r > 0 && end_start == 0)
      end_start = i + 1;
    if (e->kind == K_FINISHED && end_stop == 0)
      end_stop = i + 1;
    if (r > 0 && r < rank && bad_order++ == 0) {
      bad_kind = e->kind;
      bad_rank = rank;
    } else if (r > rank) {
      rank = r;
    }
    if (e->kind != K_PAGE)
      continue;
    if (!is_origin(e->text) && bad_site[0] == '\0')
      copy(bad_site, sizeof(bad_site), e->text);
    for (j = i + 1; j < event_count && twice[0] == '\0'; j++)
      if (events[j].id == s->id && events[j].kind == K_PAGE &&
          strcmp(events[j].text, e->text) == 0)
        copy(twice, sizeof(twice), e->text);
  }
  /* The end sequence runs without pumping, so no other session's event comes
     inside it. Profile traces carry id 0. */
  for (i = end_start; end_start > 0 && i + 1 < end_stop; i++)
    interleaved +=
        events[i].id != s->id && events[i].id != 0 && events[i].on_gui;
  unlock();
  check(interleaved == 0,
        "%d event(s) of other sessions came between this session's end "
        "callbacks, so the backend pumped there",
        interleaved);
  check(after_finish == 0, "a callback ran after on_finished (%d time(s))",
        after_finish);
  check(bad_order == 0,
        "end order: on_page, on_info, on_cookie, on_finished; got kind %d "
        "after rank %d",
        bad_kind, bad_rank);
  check(bad_site[0] == '\0',
        "on_page reported %s, which is not a server origin", bad_site);
  check(twice[0] == '\0', "on_page reported %s twice", twice);
  check(off_gui == 0,
        "thread: %d callback(s) ran off the thread that called open()",
        off_gui);
  if (!s->unconfigured) {
    check(close_traced, "no trace CLOSE event with status %s",
          result_name(s->result));
    check(!s->opened || open_traced, "no trace OPEN event for the session");
    check(nav_started || count_kind(s->id, K_PAGE, NULL) == 0,
          "on_page reported a site, but no trace NAV_START event came");
    check(bad_status == 0,
          "trace NAV_DONE status %d is neither an HTTP status nor -1",
          (int) status_seen);
  }
  check(count_kind(s->id, K_INFO, "tls-error") == 0,
        "on_info: tls-error came, but the backend pins the server's "
        "certificate");
  check(s->crash_expected || count_kind(s->id, K_INFO, "renderer-crash") == 0,
        "on_info: renderer-crash came, but no renderer crashed");
  if (!s->opened)
    return;
  for (j = 0; j < sizeof(end_keys) / sizeof(end_keys[0]); j++) {
    int n = count_kind(s->id, K_INFO, end_keys[j]);

    /* After BROWSER_GONE only final-url is required. */
    if (s->result == HTS_BL_RESULT_BROWSER_GONE &&
        strcmp(end_keys[j], "final-url") != 0)
      check(n <= 1,
            "on_info: %s came %d times after BROWSER_GONE, want at most once",
            end_keys[j], n);
    else
      check(n == 1,
            "on_info: %s came %d times at the end of a %s session, want once",
            end_keys[j], n, result_name(s->result));
  }
  info_value(s->id, "final-url", value, sizeof(value));
  if (value[0] != '\0' || s->url != NULL)
    check(strncmp(value, "http://", 7) == 0 ||
              strncmp(value, "https://", 8) == 0,
          "on_info: final-url is \"%s\" at the end of a %s session, want an "
          "http(s) address",
          value, result_name(s->result));
  if (s->unconfigured)
    return;
  if (count_kind(s->id, K_INFO, "window-size") > 0) {
    info_value(s->id, "window-size", value, sizeof(value));
    check(strcmp(value, s->want_size != NULL ? s->want_size : "640x400") == 0,
          "on_info: window-size is \"%s\", want %s", value,
          s->want_size != NULL ? s->want_size : "640x400");
  }
  if (count_kind(s->id, K_INFO, "user-agent") > 0) {
    info_value(s->id, "user-agent", value, sizeof(value));
    check(strcmp(value, SUITE_UA) == 0,
          "on_info: user-agent is \"%s\", configure() set %s", value, SUITE_UA);
  }
}

/* What session() runs. Unset fields are zero. */
typedef struct session_spec {
  int32_t mode;
  const char *profile;
  const char *url;
  int action;       /* ACT_*, done by the helper thread */
  const char *path; /* the page load that triggers the action */
  int32_t close_mode;
  uint32_t delay_ms; /* ACT_CLOSE waits this long after the page load */
  int self_close_on_open;
  int cookie_budget, page_budget;
  int wait_close;    /* check that the helper's close() did not block */
  int close_on_page; /* close(DISCARD) from the first on_page */
  int crash_expected;
  int32_t width, height; /* the request's web view size */
  const char *want_size; /* the window-size on_info wants, default 640x400 */
  void (*on_open_hook)(sess *);
} session_spec;

/* Runs one session with run() and its helper thread. */
static int32_t session(sess *s, const session_spec *spec, helper *hout) {
  hts_browser_login_request req;
  helper h;
  bl_thread t;
  int spawned;
  int32_t r;

  memset(s, 0, sizeof(*s));
  s->self_close_on_open = spec->self_close_on_open;
  s->cookie_budget = spec->cookie_budget;
  s->page_budget = spec->page_budget;
  s->close_on_page = spec->close_on_page;
  s->crash_expected = spec->crash_expected;
  s->want_size = spec->want_size;
  s->on_open_hook = spec->on_open_hook;
  if (spec->wait_close)
    s->on_finished_hook = wait_close_returned;
  request_init(&req, s, spec->mode, spec->profile, spec->url);
  req.width = spec->width;
  req.height = spec->height;
  memset(&h, 0, sizeof(h));
  h.s = s;
  h.action = spec->action;
  h.path = spec->path;
  h.close_mode = spec->close_mode;
  h.delay_ms = spec->delay_ms;
  s->helper = &h;
  spawned = thread_spawn(&t, helper_main, &h);
  check(spawned, "could not start the helper thread");
  r = bl_run(&req);
  if (spawned)
    thread_join(t);
  s->helper = NULL;
  check(!h.timed_out,
        "the session did not end within %d s, so the suite closed it",
        (int) (eng->session_ms / 1000));
  if (spec->wait_close && h.acted)
    check(!s->close_blocked,
          "close() from another thread had not returned when on_finished ran: "
          "it must post and never block");
  if (hout != NULL)
    *hout = h;
  check_session(s, r);
  return r;
}

static int sess_opened(void *arg) {
  sess *s = arg;
  int v;

  lock();
  v = s->opened;
  unlock();
  return v;
}

static int sess_finished(void *arg) {
  sess *s = arg;
  int v;

  lock();
  v = s->finished;
  unlock();
  return v;
}

static int never(void *arg) {
  (void) arg;
  return 0;
}

/* Pumps the host loop for MS milliseconds. */
static void pump_for(uint32_t ms) { host_loop(host_ctx, never, NULL, ms); }

/* A page load the host loop waits for. */
typedef struct nav_wait {
  sess *s;
  const char *path;
} nav_wait;

static int nav_done(void *arg) {
  nav_wait *w = arg;
  hts_browser_login_id id;

  lock();
  id = w->s->id;
  unlock();
  return id != 0 && saw_nav_done(id, w->path);
}

/* Pumps the host loop until session S has loaded PATH. */
static int wait_nav(sess *s, const char *path) {
  nav_wait w;

  w.s = s;
  w.path = path;
  return host_loop(host_ctx, nav_done, &w, eng->session_ms);
}

/* Opens a session with open(), so the host loop pumps it, and returns its id,
   or 0 with *RESULT set. */
static hts_browser_login_id open_plain(sess *s, int32_t mode,
                                       const char *profile, const char *url,
                                       int32_t *result) {
  hts_browser_login_request req;
  hts_browser_login_id id;

  memset(s, 0, sizeof(*s));
  request_init(&req, s, mode, profile, url);
  *result = HTS_BL_RESULT_NONE;
  id = open_req(&req, result);
  lock();
  s->id = id;
  unlock();
  return id;
}

/* Pumps the host loop until a plain open() session ends, closing it first. */
static void finish_open_session(sess *s) {
  if (!sess_finished(s)) {
    api->close(s->id, HTS_BL_CLOSE_DISCARD);
    host_loop(host_ctx, sess_finished, s, eng->session_ms);
  }
}

/* The login cookies blserver.py sets, and what each must look like. */
/* No SameSite attribute: UNKNOWN, NONE, or the LAX default. */
#define SS_UNSET (-2)

typedef struct cookie_want {
  const char *name;
  int https_only;
  int domain_cookie; /* Domain= set: host_only 0 and a leading dot */
  int http_only, secure;
  int same_site;
  int persistent;
} cookie_want;

static const cookie_want login_cookies[] = {
    {.name = "sid", .http_only = 1, .same_site = HTS_BL_SAMESITE_LAX},
    {.name = "persist", .same_site = SS_UNSET, .persistent = 1},
    {.name = "domcookie", .domain_cookie = 1, .same_site = SS_UNSET},
    {.name = "strict", .same_site = HTS_BL_SAMESITE_STRICT},
    {.name = "jsvisible", .same_site = SS_UNSET},
    {.name = "nonesecure",
     .https_only = 1,
     .secure = 1,
     .same_site = HTS_BL_SAMESITE_NONE},
    {.name = "secureonly", .https_only = 1, .secure = 1, .same_site = SS_UNSET},
};

#define N_LOGIN_COOKIES (sizeof(login_cookies) / sizeof(login_cookies[0]))

static const cookie_rec *find_cookie(hts_browser_login_id id,
                                     const char *name) {
  size_t i;

  for (i = 0; i < cookie_count; i++)
    if (cookies[i].id == id && strcmp(cookies[i].name, name) == 0)
      return &cookies[i];
  return NULL;
}

static int count_cookie(hts_browser_login_id id, const char *name) {
  size_t i;
  int n = 0;

  for (i = 0; i < cookie_count; i++)
    n += cookies[i].id == id && strcmp(cookies[i].name, name) == 0;
  return n;
}

/* Is NAME one of the login cookies? */
static int is_login_cookie(const char *name) {
  size_t i;

  for (i = 0; i < N_LOGIN_COOKIES; i++)
    if (strcmp(login_cookies[i].name, name) == 0)
      return 1;
  return 0;
}

/* Checks the session's cookies against the server's last login on HOST: all
   of them, or ONLY that one. */
static void check_cookies_of(hts_browser_login_id id, const char *host,
                             const char *only) {
  jnode *state = server_json("/state");
  const jnode *issued = last_issued(state);
  const jnode *values = jget(issued, "cookies");
  const jnode *pe = jget(issued, "persist_expires");
  const char *scheme = jstr(issued, "scheme");
  const char *parent = strchr(host, '.');
  int https = scheme != NULL && strcmp(scheme, "https") == 0;
  size_t i;

  if (!check(values != NULL && pe != NULL && pe->type == J_NUM,
             "the server issued no login"))
    goto out;
  for (i = 0; i < cookie_count; i++)
    if (cookies[i].id == id && !is_login_cookie(cookies[i].name)) {
      fail("cookie %s was not set by the login", cookies[i].name);
      break;
    }
  for (i = 0; i < N_LOGIN_COOKIES; i++) {
    const cookie_want *w = &login_cookies[i];
    const cookie_rec *c = find_cookie(id, w->name);
    const char *want = jstr(values, w->name);
    char domain[300];
    int64_t exp_lo = w->persistent ? (int64_t) pe->num - 2 : -1;
    int64_t exp_hi = w->persistent ? (int64_t) pe->num + 2 : -1;
    int ss_ok;

    if ((w->https_only && !https) ||
        (only != NULL && strcmp(w->name, only) != 0))
      continue;
    if (!check(c != NULL, "cookie %s was not reported", w->name))
      continue;
    check(count_cookie(id, w->name) == 1, "cookie %s came %d times, want once",
          w->name, count_cookie(id, w->name));
    check(want != NULL && strcmp(c->value, want) == 0,
          "cookie %s: value %s, the server set %s", w->name, c->value,
          want != NULL ? want : "(none)");
    check(c->size >= HTS_BL_COOKIE_SIZE_1, "cookie %s: size %u", w->name,
          (unsigned) c->size);
    check(c->reserved == 0, "cookie %s: reserved is %d, want 0", w->name,
          (int) c->reserved);
    check(strcmp(c->path, "/") == 0, "cookie %s: path %s", w->name, c->path);
    copy(domain, sizeof(domain), w->domain_cookie ? parent : host);
    check(c->host_only == !w->domain_cookie && strcmp(c->domain, domain) == 0,
          "host_only: %s has host_only %d domain %s, want %d %s", w->name,
          (int) c->host_only, c->domain, !w->domain_cookie, domain);
    check(c->http_only == w->http_only && c->secure == w->secure,
          "flags: %s has http_only %d secure %d, want %d %d", w->name,
          (int) c->http_only, (int) c->secure, w->http_only, w->secure);
    check(c->expires >= exp_lo && c->expires <= exp_hi,
          "expires: %s has %lld, want %lld", w->name, (long long) c->expires,
          (long long) (w->persistent ? (int64_t) pe->num : -1));
    ss_ok =
        c->same_site == w->same_site ||
        (eng->samesite_unknown && c->same_site == HTS_BL_SAMESITE_UNKNOWN) ||
        (w->same_site == SS_UNSET && (c->same_site == HTS_BL_SAMESITE_UNKNOWN ||
                                      c->same_site == HTS_BL_SAMESITE_NONE ||
                                      c->same_site == HTS_BL_SAMESITE_LAX));
    check(ss_ok, "same_site: %s has %d, want %d", w->name, (int) c->same_site,
          w->same_site);
  }
out:
  jfree(state);
}

static void check_login_cookies(hts_browser_login_id id, const char *host) {
  check_cookies_of(id, host, NULL);
}

/* A site on_page must report: REDIRECT_ONLY sites only sent a 302. */
typedef struct page_want {
  const char *origin; /* a ready-file key */
  int redirect_only;
  int popup_only; /* a popup's page, which an engine skipping popup may omit */
} page_want;

/* Checks the session's on_page sites: the expected ones, in this order. */
static void check_pages(hts_browser_login_id id, const page_want *want,
                        size_t n) {
  size_t i, k;
  int last = -1;
  char unknown[600] = "", late[600] = "", early[600] = "";

  lock();
  for (i = 0; i < event_count; i++) {
    int at = -1;

    if (events[i].id != id || events[i].kind != K_PAGE)
      continue;
    for (k = 0; k < n; k++)
      if (strcmp(events[i].text, ready_str(want[k].origin)) == 0)
        at = (int) k;
    if (at < 0) {
      if (unknown[0] == '\0')
        copy(unknown, sizeof(unknown), events[i].text);
    } else if (at < last) {
      if (late[0] == '\0') {
        copy(late, sizeof(late), events[i].text);
        copy(early, sizeof(early), ready_str(want[last].origin));
      }
    } else {
      last = at;
    }
  }
  unlock();
  check(unknown[0] == '\0', "on_page reported %s, a site this case never loads",
        unknown);
  check(late[0] == '\0', "on_page order: %s came after %s", late, early);
  for (k = 0; k < n; k++) {
    const char *site = ready_str(want[k].origin);

    if ((want[k].redirect_only && !eng->reports_redirect_sites) ||
        (want[k].popup_only && engine_skips("popup")))
      continue;
    check(count_kind(id, K_PAGE, site) > 0,
          want[k].redirect_only
              ? "on_page did not report the redirect's site %s"
              : "on_page did not report %s",
          site);
  }
}

/* Returns the /log array, or records a FAIL and returns NULL. */
static jnode *server_log(void) {
  jnode *log = server_json("/log");

  if (check(log != NULL && log->type == J_ARR,
            "could not read /log from the test server"))
    return log;
  jfree(log);
  return NULL;
}

/* How check_log_header compares a header field with the value. */
enum { LOG_EXACT, LOG_FIRST_TAG, LOG_NOT };

/* Every request the backend sent, as /log saw it, carries VALUE in header
   field KEY. LOG_FIRST_TAG compares only the first tag of a list, as in
   "fr-FR,fr;q=0.9". LOG_NOT wants any value but VALUE. */
static void check_log_header(const char *key, const char *value, int how) {
  jnode *log = server_log();
  size_t i;
  int seen = 0;

  if (log == NULL)
    return;
  for (i = 0; i < log->count; i++) {
    const char *path = jstr(log->items[i], "path");
    const char *got = jstr(log->items[i], key);
    int ok;

    if (path == NULL || is_control_path(path))
      continue;
    seen++;
    if (how == LOG_FIRST_TAG)
      ok = got != NULL && strncmp(got, value, strlen(value)) == 0 &&
           strchr(",;", got[strlen(value)]) != NULL;
    else if (how == LOG_NOT)
      ok = got == NULL || strcmp(got, value) != 0;
    else
      ok = got != NULL && strcmp(got, value) == 0;
    if (!check(ok, "%s: the request for %s sent \"%s\", %s %s", key, path,
               got != NULL ? got : "(none)",
               how == LOG_NOT ? "want anything but" : "configure() set", value))
      break;
  }
  check(seen > 0, "%s: the server logged no request from the backend", key);
  jfree(log);
}

/* How many requests has the server logged so far? */
static size_t log_length(void) {
  jnode *log = server_json("/log");
  size_t n = log != NULL ? log->count : 0;

  jfree(log);
  return n;
}

/* Says whether the first /protected request logged from index FROM on carried
   the sid cookie. */
static const char *protected_sid_after(size_t from) {
  jnode *log = server_json("/log");
  const char *verdict = "was never sent";
  size_t i, k;

  for (i = from; log != NULL && i < log->count; i++) {
    const char *path = jstr(log->items[i], "path");
    const jnode *ck = jget(log->items[i], "cookies");

    if (path == NULL || strncmp(path, "/protected", 10) != 0 ||
        (path[10] != '\0' && path[10] != '?'))
      continue;
    verdict = "carried no sid";
    for (k = 0; ck != NULL && k < ck->count; k++)
      if (ck->items[k]->str != NULL && strcmp(ck->items[k]->str, "sid") == 0)
        verdict = "carried sid";
    break;
  }
  jfree(log);
  return verdict;
}

/* Returns the server's login count, or -1 when /state has none. */
static int logins_of(const jnode *st) {
  const jnode *n = jget(st, "logins");

  return n != NULL && n->type == J_NUM ? (int) n->num : -1;
}

/* --- cases --- */

/* Returns 0 when the tables are unusable, so the run stops. */
static int case_abi(void) {
  int ok = 1;

  set_case("abi");
  ok &= check(api->abi == HTS_BROWSER_LOGIN_ABI, "api->abi is %u",
              (unsigned) api->abi);
  ok &= check(api->size >= HTS_BL_API_SIZE_1, "api->size %u below ABI 1 size",
              (unsigned) api->size);
  ok &= check(api->available && api->open && api->run && api->close &&
                  api->cookies && api->forget,
              "an ABI 1 member of the api table is NULL");
  ok &= check(tapi->abi == HTS_BROWSER_LOGIN_ABI, "test api abi is %u",
              (unsigned) tapi->abi);
  ok &= check(tapi->size >= HTS_BL_TEST_API_SIZE_1,
              "test api size %u below ABI 1 size", (unsigned) tapi->size);
  ok &= check(tapi->configure && tapi->crash_renderer && tapi->storage &&
                  tapi->screenshot,
              "an ABI 1 member of the test table is NULL");
  if (opt->get != NULL)
    check(opt->get(HTS_BROWSER_LOGIN_ABI + 1) == NULL,
          "the entry point served an unknown ABI");
  if (opt->get_test != NULL)
    check(opt->get_test(HTS_BROWSER_LOGIN_ABI + 1) == NULL,
          "the test entry point served an unknown ABI");
  return ok;
}

static int avail_thread_result;

static void available_thread(void *arg) {
  char v[HTS_BL_VERSION_MAX];

  (void) arg;
  avail_thread_result = api->available(v, sizeof(v));
}

static void case_bad_request(void) {
  hts_browser_login_request req;

  struct {
    hts_browser_login_request req;
    char tail[32];
  } big;

  sess b, *x;
  bl_thread t;
  char ver[16], big_ver[HTS_BL_VERSION_MAX];
  int32_t r = HTS_BL_RESULT_NONE;
  hts_browser_login_id id;
  size_t i;
  int tail_kept = 1;

  set_case("bad-request");
  configure(NULL, NULL, 0);
  /* Each call gets its own sess, so a wrongly accepted one names no other. */
  request_init(&req, refusable(), HTS_BL_PROFILE_MEMORY, "bl-bad", NULL);
  req.size = HTS_BL_REQUEST_SIZE_1 - 1;
  id = open_req(&req, &r);
  if (id != 0)
    api->close(id, HTS_BL_CLOSE_DISCARD);
  check(id == 0 && r == HTS_BL_RESULT_BAD_REQUEST,
        "BAD_REQUEST: open() with a size below ABI 1 answered id %s, %s",
        id != 0 ? "non-zero" : "0", result_name(r));
  req.ctx = refusable();
  id = open_req(&req, NULL);
  if (id != 0)
    api->close(id, HTS_BL_CLOSE_DISCARD);
  check(id == 0,
        "BAD_REQUEST: open() with a NULL result pointer opened a session");
  req.size = sizeof(req);
  req.on_finished = NULL;
  r = HTS_BL_RESULT_NONE;
  req.ctx = refusable();
  id = open_req(&req, &r);
  if (id != 0)
    api->close(id, HTS_BL_CLOSE_DISCARD);
  check(id == 0 && r == HTS_BL_RESULT_BAD_REQUEST,
        "BAD_REQUEST: open() with no on_finished answered %s", result_name(r));
  req.on_finished = cb_finished;
  req.profile_mode = 7;
  req.ctx = x = refusable();
  x->self_close_on_open = 1;
  check(run_req(&req) == HTS_BL_RESULT_BAD_REQUEST,
        "BAD_REQUEST: run() with profile_mode 7 was accepted");
  req.profile_mode = -1;
  req.ctx = x = refusable();
  x->self_close_on_open = 1;
  check(run_req(&req) == HTS_BL_RESULT_BAD_REQUEST,
        "BAD_REQUEST: run() with profile_mode -1 was accepted");
  check(cookies_call("bl-bad", 7, cb_cookie, refusable()) ==
            HTS_BL_RESULT_BAD_REQUEST,
        "BAD_REQUEST: cookies() with profile_mode 7 was accepted");
  check(cookies_call("bl-bad", HTS_BL_PROFILE_MEMORY, NULL, NULL) ==
            HTS_BL_RESULT_BAD_REQUEST,
        "BAD_REQUEST: cookies() with no on_cookie was accepted");
  check(api->forget("bl-bad", 7, 0) == HTS_BL_RESULT_BAD_REQUEST,
        "BAD_REQUEST: forget() with profile_mode 7 was accepted");

  /* A request above the ABI 1 size is valid. */
  set_case("big-request");
  memset(&big, 0, sizeof(big));
  memset(&b, 0, sizeof(b));
  b.self_close_on_open = 1;
  request_init(&big.req, &b, HTS_BL_PROFILE_MEMORY, "bl-big", NULL);
  big.req.size = (uint32_t) sizeof(big);
  r = bl_run(&big.req);
  check(r == HTS_BL_RESULT_DISCARDED,
        "a request %u bytes long, above the ABI 1 size, answered %s",
        (unsigned) sizeof(big), result_name(r));
  if (r != HTS_BL_RESULT_BAD_REQUEST)
    check_session(&b, r);
  api->forget("bl-big", HTS_BL_PROFILE_MEMORY, 2000);

  /* available() gives a version, cut to fit, and answers on any thread. */
  set_case("available");
  memset(big_ver, 0, sizeof(big_ver));
  r = api->available(big_ver, sizeof(big_ver));
  check(r == 1 && big_ver[0] != '\0',
        "available() answered %d with version \"%s\", want 1 and a version",
        (int) r, big_ver);
  avail_thread_result = -1;
  if (check(thread_spawn(&t, available_thread, NULL),
            "could not start a thread")) {
    thread_join(t);
    check(avail_thread_result == 1,
          "available() from another thread answered %d", avail_thread_result);
  }
  memset(ver, 'Z', sizeof(ver));
  check(api->available(ver, 4) == 1, "available() answered 0");
  for (i = 4; i < sizeof(ver); i++)
    tail_kept = tail_kept && ver[i] == 'Z';
  check(memchr(ver, '\0', 4) != NULL && tail_kept,
        "available() wrote past a 4-byte version buffer, or left it "
        "unterminated");
  memset(ver, 'Z', sizeof(ver));
  check(api->available(ver, 0) == 1 && ver[0] == 'Z',
        "available() wrote into a 0-byte version buffer");
}

/* How many traces EV came, for session ID or, when ID is 0, for any session,
   with DETAIL when it is not NULL? */
static int count_trace(hts_browser_login_id id, int32_t ev,
                       const char *detail) {
  size_t i;
  int n = 0;

  lock();
  for (i = 0; i < event_count; i++)
    if (events[i].kind == K_TRACE && events[i].code == ev &&
        (id == 0 || events[i].id == id) &&
        (detail == NULL || strcmp(events[i].text2, detail) == 0))
      n++;
  unlock();
  return n;
}

static void case_done(void) {
  sess s;
  char url[600], prefix[600], host[256], final_url[600];
  static const page_want pages[] = {{.origin = "https_bl"}};
  int destroyed;
  int32_t r;

  set_case("done");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  host_of(host, sizeof(host), "https_bl");
  /* A strict prefix of the page, since the rule matches a prefix. */
  url_of(prefix, sizeof(prefix), "https_bl", "/protect");
  configure(prefix, NULL, 0);
  /* A close() once the session started ending does nothing. */
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-done",
                               .url = url,
                               .close_on_page = 1},
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON, "Done: expected DONE_BUTTON, got %s",
        result_name(r));
  check_login_cookies(s.id, host);
  check_pages(s.id, pages, 1);
  info_value(s.id, "final-url", final_url, sizeof(final_url));
  check(strcmp(final_url, url) == 0, "on_info: final-url is \"%s\", want %s",
        final_url, url);
  check_log_header("user_agent", SUITE_UA, LOG_EXACT);
  check(count_trace(s.id, HTS_BL_EV_COOKIE, "sid") > 0,
        "no trace COOKIE event names sid");
  check(count_trace(0, HTS_BL_EV_PROFILE_CREATED, "bl-done") > 0,
        "no trace PROFILE_CREATED event names bl-done");
  destroyed = count_trace(0, HTS_BL_EV_PROFILE_DESTROYED, NULL);
  r = api->forget("bl-done", HTS_BL_PROFILE_MEMORY, 2000);
  check(forget_ok(r), "forget() of a MEMORY profile answered %s",
        result_name(r));
  check(count_trace(0, HTS_BL_EV_PROFILE_DESTROYED, NULL) > destroyed,
        "forget() traced no PROFILE_DESTROYED event");
}

static void case_window(void) {
  sess s;
  char url[600], host[256], final_url[600];
  static const page_want pages[] = {{.origin = "https_bl"}};
  int32_t r;

  set_case("window");
  if (!eng->script_close) {
    skip("%s ignores window.close(), and no hook presses the close button",
         eng->name);
    return;
  }
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/login?next=/close-window");
  host_of(host, sizeof(host), "https_bl");
  configure(NULL, NULL, 0);
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-window",
                               .url = url},
              NULL);
  check(r == HTS_BL_RESULT_DONE_WINDOW, "WINDOW: expected DONE_WINDOW, got %s",
        result_name(r));
  info_value(s.id, "final-url", final_url, sizeof(final_url));
  check(url_path_is(final_url, "/close-window"),
        "on_info: final-url is \"%s\" at the end of a DONE_WINDOW session, "
        "want the /close-window page",
        final_url);
  check_login_cookies(s.id, host);
  check_pages(s.id, pages, 1);
  api->forget("bl-window", HTS_BL_PROFILE_MEMORY, 2000);
}

/* How many times has the server served PATH? */
static int server_hits(const char *path) {
  jnode *st = server_json("/state");
  const jnode *n = jget(jget(st, "hits"), path);
  int hits = n != NULL && n->type == J_NUM ? (int) n->num : 0;

  jfree(st);
  return hits;
}

/* Is URL the page PATH, query aside, on the ready URL BASE's host and port? */
static int url_at(const char *url, const char *base, const char *path) {
  char want[600];
  size_t n;

  url_of(want, sizeof(want), base, path);
  n = strlen(want);
  return strncmp(url, want, n) == 0 && (url[n] == '\0' || url[n] == '?');
}

/* Is URL on the ready URL BASE's host and port? */
static int url_on(const char *url, const char *base) {
  char want[600];

  url_of(want, sizeof(want), base, "/");
  return strncmp(url, want, strlen(want)) == 0;
}

#define MAX_MAIN_PATHS 8

/* Checks the traces recorded since event FROM. No NAV trace may name the
   popup's host or its login page on the opener's host, under any id. Those of
   session ID must name a page of MAIN_PATHS on the main host, at most once per
   load the server served. Only session ID may trace OPEN, once, and CLOSE, at
   most once. */
static void check_popup_traces(hts_browser_login_id id, size_t from,
                               const char *const *main_paths) {
  char popup_url[600] = "", other_url[600] = "";
  int starts[MAX_MAIN_PATHS] = {0}, dones[MAX_MAIN_PATHS] = {0};
  hts_browser_login_id stray = 0, other_id = 0;
  int have_stray = 0, have_other = 0, other_code = 0;
  size_t i, j;

  lock();
  for (i = from; i < event_count; i++) {
    const event *e = &events[i];
    int known = 0;

    if (e->kind == K_TRACE &&
        (e->code == HTS_BL_EV_OPEN || e->code == HTS_BL_EV_CLOSE) &&
        e->id != id && !have_other) {
      have_other = 1;
      other_code = e->code;
      other_id = e->id;
    }
    if (e->kind != K_TRACE ||
        (e->code != HTS_BL_EV_NAV_START && e->code != HTS_BL_EV_NAV_DONE))
      continue;
    if (url_on(e->text, "https_localhost") ||
        url_at(e->text, "https_bl", "/login")) {
      if (popup_url[0] == '\0')
        copy(popup_url, sizeof(popup_url), e->text);
      continue;
    }
    if (e->id == id) {
      for (j = 0; main_paths[j] != NULL && j < MAX_MAIN_PATHS && !known; j++)
        if (url_at(e->text, "https_bl", main_paths[j])) {
          known = 1;
          if (e->code == HTS_BL_EV_NAV_START)
            starts[j]++;
          else
            dones[j]++;
        }
      if (!known && other_url[0] == '\0')
        copy(other_url, sizeof(other_url), e->text);
      continue;
    }
    for (j = 0; j < used_count && !known; j++)
      known = used_ids[j] == e->id;
    if (!known && !have_stray) {
      have_stray = 1;
      stray = e->id;
    }
  }
  unlock();
  check(popup_url[0] == '\0',
        "a NAV trace named %s, on the popup's host or its login page: a "
        "popup emits no NAV trace",
        popup_url);
  check(count_trace(id, HTS_BL_EV_OPEN, NULL) == 1 &&
            count_trace(id, HTS_BL_EV_CLOSE, NULL) <= 1,
        "session %lu has %d OPEN and %d CLOSE traces, want 1 and at most 1: a "
        "popup is no session of its own",
        (unsigned long) id, count_trace(id, HTS_BL_EV_OPEN, NULL),
        count_trace(id, HTS_BL_EV_CLOSE, NULL));
  check(!have_other,
        "a%s trace came with id %lu, not the session's: a popup is no session "
        "of its own",
        other_code == HTS_BL_EV_OPEN ? "n OPEN" : " CLOSE",
        (unsigned long) other_id);
  check(other_url[0] == '\0',
        "a NAV trace named %s, which the main window never loads: a popup "
        "emits no NAV trace",
        other_url);
  check(!have_stray,
        "a NAV trace came with id %lu, a session that never opened: a popup "
        "emits no NAV trace",
        (unsigned long) stray);
  for (j = 0; main_paths[j] != NULL && j < MAX_MAIN_PATHS; j++) {
    int hits = server_hits(main_paths[j]);

    check(starts[j] <= hits && dones[j] <= hits,
          "%d NAV_START and %d NAV_DONE traces named %s, which the server "
          "served %d time(s): a popup emits no NAV trace",
          starts[j], dones[j], main_paths[j], hits);
  }
}

static size_t event_mark(void) {
  size_t n;

  lock();
  n = event_count;
  unlock();
  return n;
}

/* Gives profile PROFILE the popupseed cookie on the popup's host, which the
   popup's sign-in page asks for. */
static void popup_seed(const char *profile) {
  char url[600], prefix[600];
  sess s;
  int32_t r;

  url_of(url, sizeof(url), "https_localhost", "/popup/seed");
  url_of(prefix, sizeof(prefix), "https_localhost", "/popup/seeded");
  configure(prefix, NULL, 0);
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = profile,
                               .url = url},
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON,
        "the popupseed session: expected DONE_BUTTON, got %s", result_name(r));
}

/* Runs the server's popup page of KIND, which ends at /popup/done. */
static int32_t popup_session(sess *s, const char *kind, const char *profile,
                             char *final_url, size_t size) {
  char url[600], prefix[600], path[64];
  int32_t r;

  snprintf(path, sizeof(path), "/popup?open=%s", kind);
  url_of(url, sizeof(url), "https_bl", path);
  url_of(prefix, sizeof(prefix), "https_bl", "/popup/done");
  configure(prefix, NULL, 0);
  r = session(s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = profile,
                               .url = url},
              NULL);
  info_value(s->id, "final-url", final_url, size);
  return r;
}

static const char *const popup_main_paths[] = {"/popup", "/popup/redeem",
                                               "/popup/done", NULL};

/* How a staying popup ends. */
typedef enum stay_end {
  STAY_LOGIN, /* on a login form on its own host */
  STAY_CLOSE, /* by closing itself */
  STAY_LAND,  /* redirected to a login page on the opener's host */
  STAY_DIRECT /* sent to that login page with no redirect */
} stay_end;

typedef struct stay_step {
  const char *kind;
  stay_end end;
} stay_step;

/* A popup of KIND whose page matches done_url_prefix and holds the login form
   the automation script fills, or that closes itself. The main window stays,
   and the host closes it, so the popup's load is the session's last. */
static void popup_stays(const char *kind, stay_end end) {
  static const char *const main_paths[] = {"/popup", NULL};
  static const char *const prefixes[] = {
      "/login?next=/popup/auth&popup=stay", "/popup/close",
      "/login?next=/popup/landed&popup=land",
      "/login?next=/popup/landed&popup=direct"};
  static const char *const args[] = {"", "&close=1", "&land=1", "&land=direct"};
  /* The popup ends on the other host, unless it lands on the opener's. */
  static const page_want pages[] = {{.origin = "https_bl"},
                                    {.origin = "https_localhost"}};
  static const page_want land_pages[] = {
      {.origin = "https_bl"},
      {.origin = "https_localhost", .redirect_only = 1}};
  const char *page = end == STAY_CLOSE ? "/popup/close" : "/login";
  int home = end == STAY_LAND || end == STAY_DIRECT;
  /* A step of each kind watches longer for a late close and a slow beat. */
  int slow = end == STAY_LOGIN;
  char url[600], prefix[600], final_url[600], path[64];
  sess s;
  size_t from;
  uint32_t waited;
  int32_t r;
  int beats = 0;

  server_reset();
  snprintf(path, sizeof(path), "/popup?open=%s&stay=1%s", kind, args[end]);
  url_of(url, sizeof(url), "https_bl", path);
  url_of(prefix, sizeof(prefix), home ? "https_bl" : "https_localhost",
         prefixes[end]);
  configure(prefix, NULL, 0);
  from = event_mark();
  if (open_plain(&s, HTS_BL_PROFILE_MEMORY, "bl-popup", url, &r) == 0) {
    fail("open() of the %s staying popup page answered %s", kind,
         result_name(r));
    return;
  }
  for (waited = 0;
       waited < eng->session_ms && server_hits(page) == 0 && !sess_finished(&s);
       waited += 100)
    pump_for(100);
  check(server_hits(page) == 1,
        "the %s staying popup loaded %s %d time(s), want once", kind, page,
        server_hits(page));
  pump_for(1500);
  check(!sess_finished(&s),
        "the session ended as %s once its %s popup loaded %s%s: %s",
        result_name(s.result), kind, prefixes[end],
        end == STAY_DIRECT ? " directly" : "",
        end == STAY_CLOSE ? "window.close() in a popup closes only the popup"
                          : "done-prefix does not apply to a popup");
  for (waited = 0;
       waited < eng->session_ms && !sess_finished(&s) &&
       server_hits(end == STAY_CLOSE ? "/popup/closed" : "/popup/alive") == 0;
       waited += 100)
    pump_for(100);
  check(end == STAY_CLOSE || server_hits("/popup/alive") > 0,
        "the %s popup's page on %s never polled /popup/alive", kind,
        prefixes[end]);
  if (slow)
    pump_for(2000);
  check(server_hits("/popup/closed") == (end == STAY_CLOSE),
        "the opener saw its %s popup closed %d time(s), want %s before the "
        "host's close(): window.close() in a popup must close it, and nothing "
        "else may",
        kind, server_hits("/popup/closed"),
        end == STAY_CLOSE ? "once" : "never");
  check(!sess_finished(&s),
        "the %s staying popup's session ended as %s before the host's close()",
        kind, result_name(s.result));
  if (!sess_finished(&s)) {
    api->close(s.id, HTS_BL_CLOSE_HARVEST);
    host_loop(host_ctx, sess_finished, &s, eng->session_ms);
  }
  check(sess_finished(&s) && s.result == HTS_BL_RESULT_DONE_HOST,
        "the %s staying popup's session ended as %s, want DONE_HOST from the "
        "host's close()",
        kind, sess_finished(&s) ? result_name(s.result) : "nothing");
  if (end != STAY_CLOSE) {
    beats = server_hits("/popup/alive");
    pump_for(slow ? 2300 : 800);
  }
  /* One poll may already be in flight when the session ends. */
  check(end == STAY_CLOSE || server_hits("/popup/alive") <= beats + 1,
        "the %s popup on %s polled /popup/alive %d time(s) after its session "
        "ended, want at most 1: the session's end closes its popups",
        kind, prefixes[end], server_hits("/popup/alive") - beats);
  check(server_hits("/popup/auth") == 0 && server_hits("/popup/landed") == 0 &&
            server_hits("/login") == (end != STAY_CLOSE),
        "the automation script submitted the %s popup's login form: "
        "automation does not apply to a popup",
        kind);
  info_value(s.id, "final-url", final_url, sizeof(final_url));
  check(strcmp(final_url, url) == 0,
        "on_info: final-url is \"%s\" after the %s popup's load, want the main "
        "window's %s: a popup never changes final-url",
        final_url, kind, url);
  check_popup_traces(s.id, from, main_paths);
  if (end == STAY_LAND)
    check_pages(s.id, land_pages, 2);
  else
    check_pages(s.id, pages, end == STAY_DIRECT ? 1 : 2);
}

/* An msal-browser loginPopup: the page opens about:blank and points it at the
   sign-in page on another host, or opens that page at once. It logs in with
   the token the popup posts back. */
static void case_popup(void) {
  static const char *const kinds[] = {"blank", "https"};
  static const page_want pages[] = {{.origin = "https_bl"},
                                    {.origin = "https_localhost"}};
  static const stay_step steps[] = {
      {"blank", STAY_LOGIN},  {"blank", STAY_CLOSE}, {"https", STAY_LOGIN},
      {"https", STAY_CLOSE},  {"blank", STAY_LAND},  {"https", STAY_LAND},
      {"blank", STAY_DIRECT}, {"https", STAY_DIRECT}};
  const size_t nsteps = sizeof(steps) / sizeof(steps[0]);
  char final_url[600], host[256], popup_host[256];
  size_t i;
  int failed = failure_count();

  set_case("popup");
  if (host_skips("popup"))
    return;
  if (engine_skips("popup")) {
    skip("%s does not report its popups' pages yet", eng->name);
    return;
  }
  host_of(host, sizeof(host), "https_bl");
  host_of(popup_host, sizeof(popup_host), "https_localhost");
  for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
    const char *kind = kinds[i];
    sess s;
    jnode *st;
    const jnode *sid, *ck;
    const cookie_rec *c;
    size_t from;
    int32_t r;

    server_reset();
    popup_seed("bl-popup");
    from = event_mark();
    r = popup_session(&s, kind, "bl-popup", final_url, sizeof(final_url));
    check(r == HTS_BL_RESULT_DONE_BUTTON,
          "the %s popup login: expected DONE_BUTTON, got %s; window.close() in "
          "a popup must close only the popup",
          kind, result_name(r));
    check(server_hits("/popup/auth") == 1,
          "the %s popup loaded its sign-in page %d time(s), want once", kind,
          server_hits("/popup/auth"));
    check(strstr(final_url, "/popup/done?via=token") != NULL,
          "on_info: final-url is \"%s\" after the %s popup, want "
          "/popup/done?via=token: the page never got the token the popup "
          "posts to window.opener, or the popup sent no profile cookie",
          final_url, kind);
    st = server_json("/state");
    sid = jget(jget(last_issued(st), "cookies"), "sid");
    c = find_cookie(s.id, "sid");
    check(c != NULL && sid != NULL && sid->str != NULL &&
              strcmp(c->value, sid->str) == 0 && strcmp(c->domain, host) == 0,
          "the harvest lacks the sid the %s popup login set on %s", kind, host);
    jfree(st);
    st = server_json("/state");
    ck = jget(st, "popupck");
    c = find_cookie(s.id, "popupck");
    check(count_cookie(s.id, "popupck") == 1 && c != NULL &&
              strcmp(c->domain, popup_host) == 0 && ck != NULL &&
              ck->str != NULL && strcmp(c->value, ck->str) == 0,
          "the harvest has %d popupck, the first %s on %s, want one %s on %s, "
          "the value the %s popup's page set",
          count_cookie(s.id, "popupck"), c != NULL ? c->value : "(none)",
          c != NULL ? c->domain : "no host",
          ck != NULL && ck->str != NULL ? ck->str : "(none)", popup_host, kind);
    jfree(st);
    check_popup_traces(s.id, from, popup_main_paths);
    check_pages(s.id, pages, 2);
  }
  /* After a failure, stop: a broken backend may wait out every step. */
  for (i = 0; i < nsteps && failure_count() == failed; i++)
    popup_stays(steps[i].kind, steps[i].end);
  if (i < nsteps)
    note("skipped %lu staying-popup steps after an earlier failure",
         (unsigned long) (nsteps - i));
  api->forget("bl-popup", HTS_BL_PROFILE_MEMORY, 2000);
}

/* A popup whose first address is data: or blob: opens nothing. A javascript:
   popup may stay hidden, so its load is only noted. */
static void case_popup_refused(void) {
  static const char *const kinds[] = {"data", "blob", "javascript"};
  static const page_want pages[] = {
      {.origin = "https_bl"}, {.origin = "https_localhost", .popup_only = 1}};
  sess s;
  char final_url[600];
  size_t i;
  int32_t r;

  set_case("popup-refused");
  for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
    const char *kind = kinds[i];
    size_t from = event_mark();
    int leaked, redeemed;

    server_reset();
    r = popup_session(&s, kind, "bl-popup-refused", final_url,
                      sizeof(final_url));
    leaked = server_hits("/popup/leak");
    redeemed = server_hits("/popup/redeem");
    check(r == HTS_BL_RESULT_DONE_BUTTON,
          "the %s: popup page: expected DONE_BUTTON, got %s", kind,
          result_name(r));
    if (strcmp(kind, "javascript") == 0) {
      if (leaked > 0 || redeemed > 0)
        note("the javascript: popup ran its script: it loaded the page %d "
             "time(s) and the login %d time(s)",
             leaked, redeemed);
    } else {
      check(leaked == 0, "a %s: popup loaded its script's page", kind);
      check(redeemed == 0 && strstr(final_url, "via=timeout") != NULL &&
                find_cookie(s.id, "sid") == NULL,
            "the login completed through a %s: popup (final-url \"%s\")", kind,
            final_url);
    }
    check_popup_traces(s.id, from, popup_main_paths);
    /* A hidden javascript: popup that loaded a page reports its site. */
    check_pages(s.id, pages, leaked > 0 ? 2 : 1);
    api->forget("bl-popup-refused", HTS_BL_PROFILE_MEMORY, 2000);
  }
}

static void case_host_close(void) {
  sess s;
  helper h;
  char url[600], png[1100], host[256];
  static const page_want pages[] = {{.origin = "https_bl"}};
  int32_t r;

  set_case("host-close");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  host_of(host, sizeof(host), "https_bl");
  configure(NULL, NULL, 0);
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-host",
                               .url = url,
                               .action = ACT_CLOSE,
                               .path = "/protected",
                               .close_mode = HTS_BL_CLOSE_HARVEST,
                               .wait_close = 1},
              &h);
  check(h.acted, "the helper thread never saw /protected load");
  check(r == HTS_BL_RESULT_DONE_HOST,
        "close(HARVEST): expected DONE_HOST, got %s", result_name(r));
  check_login_cookies(s.id, host);
  check_pages(s.id, pages, 1);
  /* An ended id, and zero, which is never a session, answer NO_SESSION. */
  api->close(s.id, HTS_BL_CLOSE_HARVEST);
  snprintf(png, sizeof(png), "%s/ended.png", scratch);
  r = tapi->screenshot(s.id, png);
  if (!unsupported("screenshot", r))
    check(r == HTS_BL_RESULT_NO_SESSION,
          "NO_SESSION: screenshot() of an ended session answered %s",
          result_name(r));
  r = tapi->crash_renderer(s.id);
  if (!unsupported("crash_renderer", r))
    check(r == HTS_BL_RESULT_NO_SESSION,
          "NO_SESSION: crash_renderer() of an ended session answered %s",
          result_name(r));
  r = tapi->crash_renderer(0);
  if (!unsupported("crash_renderer", r))
    check(r == HTS_BL_RESULT_NO_SESSION,
          "NO_SESSION: crash_renderer(0) answered %s", result_name(r));

  set_case("discard");
  server_reset();
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-host",
                               .url = url,
                               .action = ACT_CLOSE,
                               .path = "/protected",
                               .close_mode = HTS_BL_CLOSE_DISCARD,
                               .wait_close = 1},
              &h);
  check(r == HTS_BL_RESULT_DISCARDED,
        "close(DISCARD): expected DISCARDED, got %s", result_name(r));
  check(count_kind(s.id, K_COOKIE, NULL) == 0,
        "DISCARDED: %d on_cookie call(s), want none",
        count_kind(s.id, K_COOKIE, NULL));
  check_pages(s.id, pages, 1);

  set_case("close-unknown-mode");
  server_reset();
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-host",
                               .url = url,
                               .action = ACT_CLOSE,
                               .path = "/protected",
                               .close_mode = 7,
                               .wait_close = 1},
              &h);
  check(r == HTS_BL_RESULT_BAD_REQUEST,
        "close() with mode 7: expected BAD_REQUEST, got %s", result_name(r));
  check(count_kind(s.id, K_COOKIE, NULL) == 0,
        "close() with mode 7: %d on_cookie call(s), want none",
        count_kind(s.id, K_COOKIE, NULL));
  api->forget("bl-host", HTS_BL_PROFILE_MEMORY, 2000);
}

static void case_browser_gone(void) {
  sess s;
  helper h;
  char url[600];
  static const page_want pages[] = {{.origin = "https_bl"}};
  int32_t r;

  set_case("browser-gone");
  if (!eng->browser_is_child) {
    skip("%s runs no browser process the suite can kill", eng->name);
    return;
  }
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  configure(NULL, NULL, 0);
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-gone",
                               .url = url,
                               .action = ACT_KILL,
                               .path = "/protected"},
              &h);
  check(h.killed > 0, "found no browser child process to kill");
  check(r == HTS_BL_RESULT_BROWSER_GONE,
        "BROWSER_GONE: expected BROWSER_GONE after the browser was killed, "
        "got %s",
        result_name(r));
  check(count_kind(s.id, K_COOKIE, NULL) == 0,
        "BROWSER_GONE: %d on_cookie call(s), want none",
        count_kind(s.id, K_COOKIE, NULL));
  check_pages(s.id, pages, 1);
  api->forget("bl-gone", HTS_BL_PROFILE_MEMORY, 2000);
}

static void case_crash(void) {
  sess s;
  char url[600], host[256];
  int32_t r, cr;

  set_case("renderer-crash");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  host_of(host, sizeof(host), "https_bl");
  configure(NULL, NULL, 0);
  lock();
  th.crash_on = "/protected";
  th.crash_result = HTS_BL_RESULT_NONE;
  unlock();
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-crash",
                               .url = url,
                               .action = ACT_WAIT_CRASH,
                               .path = "/protected",
                               .close_mode = HTS_BL_CLOSE_HARVEST,
                               .crash_expected = 1},
              NULL);
  lock();
  th.crash_on = NULL;
  cr = th.crash_result;
  unlock();
  if (!unsupported("crash_renderer", cr)) {
    check(cr == HTS_BL_RESULT_OK,
          "crash_renderer() inside a callback answered %s", result_name(cr));
    check(saw_trace(s.id, HTS_BL_EV_RENDERER_CRASH),
          "renderer crash: no RENDERER_CRASH trace");
    check(count_kind(s.id, K_INFO, "renderer-crash") >= 1,
          "renderer crash: on_info renderer-crash came %d times, want at "
          "least once",
          count_kind(s.id, K_INFO, "renderer-crash"));
    check(r == HTS_BL_RESULT_DONE_HOST,
          "renderer crash: the window must stay open until the host closes "
          "it (got %s)",
          result_name(r));
    check_login_cookies(s.id, host);
  }
  api->forget("bl-crash", HTS_BL_PROFILE_MEMORY, 2000);
}

/* Reentrancy: the BUSY column of the spec's reentrancy table, from inside
   on_open. */
static sess re_a, re_b;
static int re_b_opened_inside_open;

static void re_b_finished(sess *s) {
  (void) s;
  api->close(re_a.id, HTS_BL_CLOSE_DISCARD);
}

static void re_a_open(sess *s) {
  hts_browser_login_request req;
  sess *x;
  int32_t r;
  char ver[HTS_BL_VERSION_MAX], folder[1100];
  hts_browser_login_id bid;

  r = cookies_call("bl-re", HTS_BL_PROFILE_MEMORY, cb_cookie, s);
  check(r == HTS_BL_RESULT_BUSY,
        "BUSY: cookies() inside a callback was not refused (%s)",
        result_name(r));
  r = api->forget("bl-re-other", HTS_BL_PROFILE_MEMORY, 0);
  check(r == HTS_BL_RESULT_BUSY,
        "BUSY: forget() inside a callback was not refused (%s)",
        result_name(r));
  x = refusable();
  x->self_close_on_open = 1;
  request_init(&req, x, HTS_BL_PROFILE_MEMORY, "bl-re-x", NULL);
  r = run_req(&req);
  check(r == HTS_BL_RESULT_BUSY, "BUSY: run() inside a callback answered %s",
        result_name(r));
  r = tapi->configure(&config);
  check(r == HTS_BL_RESULT_BUSY,
        "BUSY: test configure() inside a callback answered %s", result_name(r));
  r = tapi->screenshot(s->id, "unused.png");
  if (!unsupported("screenshot", r))
    check(r == HTS_BL_RESULT_BUSY,
          "BUSY: test screenshot() inside a callback answered %s",
          result_name(r));
  check(api->available(ver, sizeof(ver)) == 1,
        "available() inside a callback answered 0");
  /* case_memory checks the folder itself. */
  r = tapi->storage("bl-re", HTS_BL_PROFILE_MEMORY, folder, sizeof(folder));
  if (!unsupported("storage", r))
    check(r == HTS_BL_RESULT_OK,
          "storage() is allowed inside a callback, answered %s",
          result_name(r));
  /* open() is allowed here, and its callbacks start after this one returns. */
  memset(&re_b, 0, sizeof(re_b));
  re_b.self_close_on_open = 1;
  re_b.on_finished_hook = re_b_finished;
  request_init(&req, &re_b, HTS_BL_PROFILE_MEMORY, "bl-re-b", NULL);
  th.probed = 0;
  th.probe_armed = 1;
  bid = open_req(&req, &r);
  th.probe_armed = 0;
  re_b_opened_inside_open = re_b.opened;
  if (!check(bid != 0, "open() inside a callback answered %s", result_name(r)))
    api->close(s->id, HTS_BL_CLOSE_DISCARD);
}

/* Every pumping call answers BUSY inside on_trace too. The session is a plain
   open(), so no pumping call of the suite's own is on the stack. */
static int busy_probed(void *arg) {
  int armed;

  (void) arg;
  lock();
  armed = th.busy_armed;
  unlock();
  return !armed;
}

/* NOT_OPEN probes a trace other than OPEN, such as a navigation's. */
static void trace_busy(int not_open) {
  static const char *const calls[] = {"run", "cookies", "forget",
                                      "test configure", "test screenshot"};
  static sess ts[2];
  sess *s = &ts[not_open != 0];
  char url[600];
  int32_t r;
  size_t i;

  url_of(url, sizeof(url), "https_bl", "/");
  for (i = 0; i < 5; i++)
    th.busy[i] = HTS_BL_RESULT_NONE;
  lock();
  th.busy_not_open = not_open;
  th.busy_armed = 1;
  unlock();
  if (open_plain(s, HTS_BL_PROFILE_MEMORY, "bl-re-trace", not_open ? url : NULL,
                 &r) == 0) {
    th.busy_armed = 0;
    fail("open() answered %s", result_name(r));
    return;
  }
  host_loop(host_ctx, not_open ? busy_probed : sess_opened, s, eng->session_ms);
  lock();
  th.busy_armed = 0;
  unlock();
  finish_open_session(s);
  check_session(s, s->result);
  for (i = 0; i < 5; i++) {
    if (i == 4 && unsupported("screenshot", th.busy[i]))
      continue;
    check(th.busy[i] == HTS_BL_RESULT_BUSY,
          "BUSY: %s() inside on_trace%s answered %s", calls[i],
          not_open ? " of a navigation" : "", result_name(th.busy[i]));
  }
  api->forget("bl-re-trace", HTS_BL_PROFILE_MEMORY, 2000);
}

static void case_reentrancy(void) {
  int32_t r;

  set_case("reentrancy");
  configure(NULL, NULL, 0);
  r = session(&re_a,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-re",
                               .on_open_hook = re_a_open},
              NULL);
  check(r == HTS_BL_RESULT_DISCARDED, "session A: expected DISCARDED, got %s",
        result_name(r));
  check(!re_b_opened_inside_open,
        "open() ran the new session's on_open before it returned");
  check(re_b.finished == 1 && re_b.result == HTS_BL_RESULT_DISCARDED,
        "session B opened from a callback: finished %d result %s",
        re_b.finished, result_name(re_b.result));
  if (re_b.opened)
    check_session(&re_b, re_b.result);
  check(!re_b.closed_in_callback_ended_early,
        "close() inside on_open ended the session before on_open returned");
  if (th.probed)
    check(th.probe_result == HTS_BL_RESULT_BUSY,
          "BUSY: open() from an on_trace inside open() answered %s",
          th.probe_result < 0 ? "a session" : result_name(th.probe_result));
  else
    note("the backend traced nothing inside open(): the on_trace BUSY row "
         "was not exercised");
  trace_busy(0);
  trace_busy(1);
  api->forget("bl-re", HTS_BL_PROFILE_MEMORY, 2000);
  api->forget("bl-re-b", HTS_BL_PROFILE_MEMORY, 2000);
  api->forget("bl-probe", HTS_BL_PROFILE_MEMORY, 2000);
}

/* forget() ends the profile's live sessions as DISCARDED before it returns.
   Meanwhile open() of that profile answers BUSY, and of another one opens. */
static sess fl_s, fl_other, *fl_late;
static int32_t fl_late_result, fl_other_result;
static hts_browser_login_id fl_late_id, fl_other_id;
static const char *fl_profile;
static int32_t fl_mode;

static void fl_finished(sess *s) {
  hts_browser_login_request req;

  (void) s;
  fl_late = refusable();
  request_init(&req, fl_late, fl_mode, fl_profile, NULL);
  fl_late_result = HTS_BL_RESULT_NONE;
  fl_late_id = open_req(&req, &fl_late_result);
  if (fl_late_id != 0)
    api->close(fl_late_id, HTS_BL_CLOSE_DISCARD);
  memset(&fl_other, 0, sizeof(fl_other));
  request_init(&req, &fl_other, HTS_BL_PROFILE_MEMORY, "bl-forget-other", NULL);
  fl_other_result = HTS_BL_RESULT_NONE;
  fl_other_id = open_req(&req, &fl_other_result);
  lock();
  fl_other.id = fl_other_id;
  unlock();
  if (fl_other_id != 0)
    api->close(fl_other_id, HTS_BL_CLOSE_DISCARD);
}

/* Logs in on PROFILE, leaves the session open, then forgets the profile. */
static void forget_live(int32_t mode, const char *profile) {
  static const page_want pages[] = {{.origin = "https_bl"}};
  char url[600];
  int32_t r, result;
  hts_browser_login_id id;
  int finished;

  server_reset();
  url_of(url, sizeof(url), "https_bl", "/login?next=/protected");
  configure(NULL, NULL, 0);
  fl_mode = mode;
  fl_profile = profile;
  fl_late_id = fl_other_id = 0;
  id = open_plain(&fl_s, mode, profile, url, &r);
  if (!check(id != 0, "open() answered %s", result_name(r)))
    return;
  fl_s.on_finished_hook = fl_finished;
  check(host_loop(host_ctx, sess_opened, &fl_s, eng->session_ms),
        "on_open never came while the host loop pumped");
  check(wait_nav(&fl_s, "/protected"), "the session never loaded /protected");
  lock();
  th.probed = 0;
  th.probe_armed = 1;
  unlock();
  r = api->forget(profile, mode, 2000);
  lock();
  th.probe_armed = 0;
  finished = fl_s.finished;
  result = fl_s.result;
  unlock();
  check(forget_ok(r), "forget() answered %s", result_name(r));
  check(finished == 1 && result == HTS_BL_RESULT_DISCARDED,
        "forget() returned before its live session ended as DISCARDED "
        "(finished %d, %s)",
        finished, result_name(result));
  check(count_kind(fl_s.id, K_COOKIE, NULL) == 0,
        "DISCARDED by forget(): %d on_cookie call(s), want none",
        count_kind(fl_s.id, K_COOKIE, NULL));
  check_pages(fl_s.id, pages, 1);
  check(fl_late_id == 0 && fl_late_result == HTS_BL_RESULT_BUSY,
        "open() of a profile during its forget() answered %s, want BUSY",
        fl_late_id != 0 ? "a session" : result_name(fl_late_result));
  check(fl_other_id != 0,
        "open() of another profile during a forget() answered %s, want a "
        "session",
        result_name(fl_other_result));
  if (th.probed)
    check(th.probe_result == HTS_BL_RESULT_BUSY,
          "BUSY: open() from an on_trace inside forget() answered %s",
          th.probe_result < 0 ? "a session" : result_name(th.probe_result));
  else
    note("the backend traced nothing inside forget(): the on_trace BUSY row "
         "was not exercised there");
  finish_open_session(&fl_s);
  check_session(&fl_s, fl_s.result);
  if (fl_late_id != 0) {
    fl_late->id = fl_late_id;
    finish_open_session(fl_late);
  }
  if (fl_other_id != 0) {
    finish_open_session(&fl_other);
    check_session(&fl_other, fl_other.result);
  }
  api->forget(profile, mode, 2000);
  api->forget("bl-forget-other", HTS_BL_PROFILE_MEMORY, 2000);
  api->forget("bl-probe", HTS_BL_PROFILE_MEMORY, 2000);
}

static void case_forget_live(void) {
  char keep[1100];

  set_case("forget-live");
  forget_live(HTS_BL_PROFILE_MEMORY, "bl-forget-live");
  set_case("forget-live-keep");
  snprintf(keep, sizeof(keep), "%s/home/blprofiles/forget-live", scratch);
  forget_live(HTS_BL_PROFILE_KEEP, keep);
}

/* Several sessions at once: A and B share a profile, C and D share another. */
static sess two[4], two_late;
static hts_browser_login_id two_late_id;

/* C's on_finished, which the host loop runs outside any pumping call: the
   BUSY rows hold in every callback, not only in on_open. */
static void two_c_finished(sess *s) {
  hts_browser_login_request req;
  int32_t r;

  r = cookies_call("bl-two", HTS_BL_PROFILE_MEMORY, cb_cookie, &two_late);
  check(r == HTS_BL_RESULT_BUSY,
        "BUSY: cookies() inside on_finished answered %s", result_name(r));
  r = api->forget("bl-two-none", HTS_BL_PROFILE_MEMORY, 0);
  check(r == HTS_BL_RESULT_BUSY,
        "BUSY: forget() inside on_finished answered %s", result_name(r));
  r = tapi->configure(&config);
  check(r == HTS_BL_RESULT_BUSY,
        "BUSY: test configure() inside on_finished answered %s",
        result_name(r));
  r = tapi->crash_renderer(s->id);
  if (!unsupported("crash_renderer", r))
    check(r == HTS_BL_RESULT_NO_SESSION,
          "NO_SESSION: crash_renderer() of a session inside its on_finished "
          "answered %s",
          result_name(r));
  memset(&two_late, 0, sizeof(two_late));
  request_init(&req, &two_late, HTS_BL_PROFILE_MEMORY, "bl-two-late", NULL);
  two_late_id = open_req(&req, &r);
  check(two_late_id != 0, "open() inside on_finished answered %s",
        result_name(r));
  lock();
  two_late.id = two_late_id;
  unlock();
  if (two_late_id != 0)
    api->close(two_late_id, HTS_BL_CLOSE_DISCARD);
}

static int two_cd_opened(void *arg) {
  (void) arg;
  return sess_opened(&two[2]) && sess_opened(&two[3]);
}

static int live_count_of(size_t from, size_t to) {
  size_t i;
  int n = 0;

  for (i = from; i < to; i++)
    n += two[i].id != 0 && !sess_finished(&two[i]);
  return n;
}

static void case_two_sessions(void) {
  static const char *const names[] = {"A", "B", "C", "D"};
  char login[600], prot[600], a_nav[700];
  jnode *st;
  int32_t r;
  hts_browser_login_id id;
  size_t i, log_mark;

  set_case("two-sessions");
  server_reset();
  url_of(login, sizeof(login), "https_bl", "/login?next=/protected");
  url_of(prot, sizeof(prot), "https_bl", "/protected");
  configure(NULL, NULL, 0);
  two_late_id = 0;
  memset(two, 0, sizeof(two));
  id = open_plain(&two[0], HTS_BL_PROFILE_MEMORY, "bl-two", login, &r);
  if (!check(id != 0, "open() of session A answered %s", result_name(r)) ||
      !check(wait_nav(&two[0], "/protected"),
             "session A never loaded /protected"))
    goto out;
  nav_done_text(two[0].id, "/protected", a_nav, sizeof(a_nav));
  log_mark = log_length();
  /* B shares A's profile, so it reaches /protected without a login. */
  id = open_plain(&two[1], HTS_BL_PROFILE_MEMORY, "bl-two", prot, &r);
  if (!check(id != 0,
             "open() of a second session on a live profile answered %s, want "
             "a session",
             result_name(r)))
    goto out;
  check(wait_nav(&two[1], "/protected"), "session B never loaded /protected");
  st = server_json("/state");
  check(logins_of(st) == 1,
        "session B logged in again, so it did not share session A's profile "
        "(%d login(s); the first /protected after A's wait %s; that wait ended "
        "on %s)",
        logins_of(st), protected_sid_after(log_mark), a_nav);
  jfree(st);
  id = open_plain(&two[2], HTS_BL_PROFILE_MEMORY, "bl-two-other", NULL, &r);
  if (id != 0)
    id = open_plain(&two[3], HTS_BL_PROFILE_MEMORY, "bl-two-other", NULL, &r);
  if (!check(id != 0, "open() of sessions C and D answered %s", result_name(r)))
    goto out;
  two[2].on_finished_hook = two_c_finished;
  check(host_loop(host_ctx, two_cd_opened, NULL, eng->session_ms),
        "sessions C and D never opened");

  /* close() touches only the session it names, and zero names none. */
  api->close(0, HTS_BL_CLOSE_DISCARD);
  api->close(0, HTS_BL_CLOSE_HARVEST);
  pump_for(300);
  check(live_count_of(0, 4) == 4, "close(0) ended %d session(s)",
        4 - live_count_of(0, 4));
  api->close(two[2].id, HTS_BL_CLOSE_HARVEST);
  host_loop(host_ctx, sess_finished, &two[2], eng->session_ms);
  check(sess_finished(&two[2]) && two[2].result == HTS_BL_RESULT_DONE_HOST,
        "close(HARVEST) of session C: it ended %s",
        sess_finished(&two[2]) ? result_name(two[2].result) : "never");
  check(live_count_of(0, 2) == 2 && live_count_of(3, 4) == 1,
        "close() of session C ended another session");
  api->close(two[2].id, HTS_BL_CLOSE_DISCARD);
  pump_for(300);
  check(live_count_of(0, 2) == 2 && live_count_of(3, 4) == 1,
        "close() of the ended session C ended another session");

  /* forget() ends every session of its profile, and only those. */
  r = api->forget("bl-two", HTS_BL_PROFILE_MEMORY, 2000);
  check(forget_ok(r), "forget() answered %s", result_name(r));
  for (i = 0; i < 2; i++)
    check(sess_finished(&two[i]) && two[i].result == HTS_BL_RESULT_DISCARDED,
          "forget() of a profile with two live sessions: session %s ended "
          "%s, want DISCARDED",
          names[i],
          sess_finished(&two[i]) ? result_name(two[i].result) : "never");
  check(live_count_of(3, 4) == 1, "forget() of one profile ended a session "
                                  "on another");
  check(count_kind(two[0].id, K_COOKIE, NULL) +
                count_kind(two[1].id, K_COOKIE, NULL) ==
            0,
        "DISCARDED by forget(): on_cookie came");
out:
  for (i = 0; i < 4; i++)
    if (two[i].id != 0) {
      finish_open_session(&two[i]);
      check_session(&two[i], two[i].result);
    }
  if (two_late_id != 0) {
    finish_open_session(&two_late);
    check_session(&two_late, two_late.result);
  }
  api->forget("bl-two", HTS_BL_PROFILE_MEMORY, 2000);
  api->forget("bl-two-other", HTS_BL_PROFILE_MEMORY, 2000);
  api->forget("bl-two-late", HTS_BL_PROFILE_MEMORY, 2000);
}

/* A close() still queued does not make a session "ending", so forget() ends
   it as DISCARDED. Then a close() made before on_open still ends the session
   after its on_open. */
static void case_queued_close(void) {
  sess q;
  static sess b;
  int32_t r;
  hts_browser_login_id id;

  set_case("queued-close");
  configure(NULL, NULL, 0);
  id = open_plain(&q, HTS_BL_PROFILE_MEMORY, "bl-queued", NULL, &r);
  if (!check(id != 0, "open() answered %s", result_name(r)))
    return;
  check(host_loop(host_ctx, sess_opened, &q, eng->session_ms),
        "on_open never came while the host loop pumped");
  api->close(q.id, HTS_BL_CLOSE_HARVEST);
  r = api->forget("bl-queued", HTS_BL_PROFILE_MEMORY, 2000);
  check(forget_ok(r), "forget() answered %s", result_name(r));
  check(sess_finished(&q) && q.result == HTS_BL_RESULT_DISCARDED,
        "forget() right after a queued close(HARVEST): the session ended %s, "
        "want DISCARDED",
        sess_finished(&q) ? result_name(q.result) : "never");
  finish_open_session(&q);
  check_session(&q, q.result);

  set_case("early-close");
  id = open_plain(&q, HTS_BL_PROFILE_MEMORY, "bl-queued", NULL, &r);
  if (!check(id != 0, "open() of a profile after its forget() answered %s",
             result_name(r)))
    return;
  api->close(q.id, HTS_BL_CLOSE_DISCARD);
  host_loop(host_ctx, sess_finished, &q, eng->session_ms);
  check(sess_finished(&q) && q.result == HTS_BL_RESULT_DISCARDED && q.opened,
        "close() before on_open: the session ended %s, on_open %s, want "
        "DISCARDED after on_open",
        sess_finished(&q) ? result_name(q.result) : "never",
        q.opened ? "came" : "never came");
  finish_open_session(&q);
  if (sess_finished(&q))
    check_session(&q, q.result);
  api->forget("bl-queued", HTS_BL_PROFILE_MEMORY, 2000);

  /* A session opened while another one's close() is queued has its on_open
     waiting, which an end sequence that pumps would run. */
  set_case("end-no-pump");
  if (open_plain(&q, HTS_BL_PROFILE_MEMORY, "bl-queued", NULL, &r) == 0) {
    fail("open() answered %s", result_name(r));
    return;
  }
  host_loop(host_ctx, sess_opened, &q, eng->session_ms);
  api->close(q.id, HTS_BL_CLOSE_DISCARD);
  id = open_plain(&b, HTS_BL_PROFILE_MEMORY, "bl-queued-b", NULL, &r);
  host_loop(host_ctx, sess_finished, &q, eng->session_ms);
  finish_open_session(&q);
  check_session(&q, q.result);
  if (check(id != 0, "open() of a second session answered %s",
            result_name(r))) {
    finish_open_session(&b);
    check_session(&b, b.result);
  }
  api->forget("bl-queued", HTS_BL_PROFILE_MEMORY, 2000);
  api->forget("bl-queued-b", HTS_BL_PROFILE_MEMORY, 2000);
}

/* Searches up to LEFT bytes of F from where it stands for any of NEEDLES,
   whose longest is LONGEST bytes. HIT names the first find, in PATH. */
static int scan_file(FILE *f, size_t left, const char *const *needles,
                     size_t longest, const char *path, char *hit,
                     size_t hit_size) {
  static char buf[1 << 20];
  size_t keep = 0, n, i, k;
  int found = 0;

  /* Each read keeps the tail of the last one, so no needle hides across
     the boundary. */
  while (!found && left > 0) {
    size_t room = sizeof(buf) - keep;

    if ((n = fread(buf + keep, 1, room < left ? room : left, f)) == 0)
      break;
    left -= n;
    n += keep;
    for (k = 0; needles[k] != NULL && !found; k++) {
      size_t len = strlen(needles[k]);

      for (i = 0; len > 0 && i + len <= n; i++)
        if (memcmp(buf + i, needles[k], len) == 0) {
          snprintf(hit, hit_size, "%s in %s", needles[k], path);
          found = 1;
          break;
        }
    }
    keep = longest > 1 && n >= longest - 1 ? longest - 1 : 0;
    memmove(buf, buf + n - keep, keep);
  }
  return found;
}

/* Searches the files under DIR, DEPTH levels down (-1: all), for any of
   NEEDLES. Above 0, SINCE skips the files older than it and the NESTED
   folders not changed since (POSIX only), and reads only the first and last
   8 MiB of each file, because other jobs write gigabytes to the shared
   folders. HIT names the first find. */
static int scan_tree(const char *dir, const char *const *needles, char *hit,
                     size_t hit_size, int depth, time_t since, int nested) {
  const size_t cap = (size_t) 8 << 20;
  size_t longest = 0, k;
  int found = 0;
#ifdef _WIN32
  char pattern[1200];
  WIN32_FIND_DATAA fd;
  HANDLE h;

  snprintf(pattern, sizeof(pattern), "%s\\*", dir);
  h = FindFirstFileA(pattern, &fd);
  if (h == INVALID_HANDLE_VALUE)
    return 0;
#else
  DIR *d = opendir(dir);
  struct dirent *e;

  if (d == NULL)
    return 0;
#endif
  for (k = 0; needles[k] != NULL; k++)
    if (strlen(needles[k]) > longest)
      longest = strlen(needles[k]);
#ifdef _WIN32
  do {
    const char *name = fd.cFileName;
    /* A junction or a link may loop, so the scan never follows one. */
    int link = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    int sub = !link && (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    int regular = !link && !sub;
#else
  while (!found && (e = readdir(d)) != NULL) {
    const char *name = e->d_name;
    struct stat st;
    int sub, regular;
#endif
    char path[1200];
    FILE *f;

    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
      continue;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
#ifndef _WIN32
    if (lstat(path, &st) != 0)
      continue;
    sub = S_ISDIR(st.st_mode);
    regular = S_ISREG(st.st_mode);
#endif
    if (sub) {
#ifndef _WIN32
      if (since > 0 && nested && st.st_mtime < since)
        continue;
#endif
      if (depth != 1)
        found = scan_tree(path, needles, hit, hit_size,
                          depth > 0 ? depth - 1 : depth, since, 1);
      continue;
    }
#ifndef _WIN32
    if (since > 0 && st.st_mtime < since)
      continue;
#endif
    if (!regular || (f = fopen(path, "rb")) == NULL)
      continue;
    found = scan_file(f, since > 0 ? cap : (size_t) -1, needles, longest, path,
                      hit, hit_size);
    if (!found && since > 0 && fgetc(f) != EOF &&
        fseek(f, -(long) cap, SEEK_END) == 0)
      found = scan_file(f, cap, needles, longest, path, hit, hit_size);
    fclose(f);
#ifdef _WIN32
  } while (!found && FindNextFileA(h, &fd));
  FindClose(h);
#else
  }
  closedir(d);
#endif
  return found;
}

static int scan_dir(const char *dir, const char *const *needles, char *hit,
                    size_t hit_size) {
  return scan_tree(dir, needles, hit, hit_size, -1, 0, 0);
}

/* The values a login left: its cookie values and the storage marker. */
typedef struct leftovers {
  char names[N_LOGIN_COOKIES][32];
  char values[N_LOGIN_COOKIES + 1][96];
  const char *needles[N_LOGIN_COOKIES + 2];
  size_t cookie_count; /* values[0..cookie_count) are cookie values */
  int has_marker;      /* values[cookie_count] is the storage marker */
} leftovers;

static void read_leftovers(leftovers *l) {
  jnode *state = server_json("/state");
  const jnode *values = jget(last_issued(state), "cookies");
  const char *marker = jstr(state, "storage_marker");
  size_t i, n = 0;

  memset(l, 0, sizeof(*l));
  for (i = 0; i < N_LOGIN_COOKIES; i++) {
    const char *v = jstr(values, login_cookies[i].name);

    if (v != NULL) {
      copy(l->names[n], sizeof(l->names[n]), login_cookies[i].name);
      copy(l->values[n], sizeof(l->values[n]), v);
      l->needles[n] = l->values[n];
      n++;
    }
  }
  l->cookie_count = n;
  if (marker != NULL) {
    copy(l->values[n], sizeof(l->values[n]), marker);
    l->needles[n] = l->values[n];
    l->has_marker = 1;
    n++;
  }
  l->needles[n] = NULL;
  jfree(state);
}

/* The value of cookie NAME in L, or "". */
static const char *leftover(const leftovers *l, const char *name) {
  size_t i;

  for (i = 0; i < l->cookie_count; i++)
    if (strcmp(l->names[i], name) == 0)
      return l->values[i];
  return "";
}

static void login_with_storage(int32_t mode, const char *profile) {
  sess s;
  char url[600], done[600];
  int32_t r;

  url_of(url, sizeof(url), "https_bl", "/login?next=%2Fstorage%3Fset%3D1");
  url_of(done, sizeof(done), "https_bl", "/storage/saved");
  server_reset();
  configure(done, NULL, 0);
  r = session(
      &s, &(session_spec) {.mode = mode, .profile = profile, .url = url}, NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON,
        "login with a storage marker: expected DONE_BUTTON, got %s",
        result_name(r));
}

/* Loads /storage again and returns the server's state after its report. */
static jnode *reload_storage(int32_t mode, const char *profile) {
  sess s;
  char url[600];

  url_of(url, sizeof(url), "https_bl", "/storage");
  jfree(server_json("/state?reset=1"));
  configure(NULL, NULL, 0);
  session(&s,
          &(session_spec) {.mode = mode,
                           .profile = profile,
                           .url = url,
                           .action = ACT_WAIT_STORAGE,
                           .path = "/storage",
                           .close_mode = HTS_BL_CLOSE_DISCARD},
          NULL);
  return server_json("/state");
}

/* Did the server's last request for PATH carry VALUE in its cookies? */
static int path_saw(const jnode *state, const char *path, const char *value) {
  const char *h = jstr(jget(state, "cookie_header"), path);

  return h != NULL && value[0] != '\0' && strstr(h, value) != NULL;
}

static int storage_saw(const jnode *state, const char *value) {
  return path_saw(state, "/storage", value);
}

/* Returns field KEY (status, local, idb) of the last storage report. */
static const char *storage_field(const jnode *state, const char *key) {
  const char *st = jstr(jget(state, "storage_seen"), key);

  return st != NULL ? st : "(no report)";
}

static const char *storage_status(const jnode *state) {
  return storage_field(state, "status");
}

/* What a cookies() call handed over: "name=value" per cookie, and a budget
   like a session's. */
typedef struct jar_list {
  char text[2048];
  int calls, budget;
} jar_list;

/* cookies_call() never relays a late call, so J is still alive. */
static int32_t HTS_BL_CALL collect(void *ctx,
                                   const hts_browser_login_cookie *c) {
  jar_list *j = ctx;

  append(j->text, sizeof(j->text), " ");
  append(j->text, sizeof(j->text), c->name != NULL ? c->name : "(null)");
  append(j->text, sizeof(j->text), "=");
  append(j->text, sizeof(j->text), c->value != NULL ? c->value : "(null)");
  j->calls++;
  return j->budget <= 0 || j->calls < j->budget;
}

/* Runs cookies() into J, whose on_cookie answers 0 at call BUDGET (0: never).
 */
static int32_t jar_budget(const char *profile, int32_t mode, jar_list *j,
                          int budget) {
  memset(j, 0, sizeof(*j));
  j->budget = budget;
  return cookies_call(profile, mode, collect, j);
}

static int32_t jar_of(const char *profile, int32_t mode, jar_list *j) {
  return jar_budget(profile, mode, j, 0);
}

/* Does the list hold cookie NAME, with VALUE when VALUE is not NULL? */
static int jar_has(const jar_list *j, const char *name, const char *value) {
  char needle[400], padded[2100];

  snprintf(padded, sizeof(padded), "%s ", j->text);
  if (value == NULL)
    snprintf(needle, sizeof(needle), " %s=", name);
  else
    snprintf(needle, sizeof(needle), " %s=%s ", name, value);
  return strstr(padded, needle) != NULL;
}

/* The MEMORY values, scanned for again at the end of the run. */
static leftovers mem_left;

static int scan_target_found; /* the last disk_has() hit */
static char scan_hit[1400];

static int disk_has(void *arg) {
  scan_target_found = scan_dir(scratch, arg, scan_hit, sizeof(scan_hit));
  return scan_target_found;
}

static time_t suite_start;

static void memory_scan(const leftovers *l, const char *when) {
  char hit[1400];
  int found = scan_dir(scratch, l->needles, hit, sizeof(hit));

#ifndef _WIN32
  /* A backend may write to a fixed path, so scan the shared temp folders. */
  if (!found)
    found = scan_tree("/tmp", l->needles, hit, sizeof(hit), 5, suite_start, 0);
  if (!found)
    found =
        scan_tree("/var/tmp", l->needles, hit, sizeof(hit), 5, suite_start, 0);
#endif
  check(!found, "MEMORY: a login value is on disk %s: %s", when, hit);
}

/* cookies() hands its cookies to this collector, which logs them under
   JAR_ID, an id no session has. */
#define JAR_ID ((hts_browser_login_id) - 1)

static int32_t HTS_BL_CALL collect_full(void *ctx,
                                        const hts_browser_login_cookie *c) {
  (void) ctx;
  log_cookie(JAR_ID, c);
  return 1;
}

/* Checks every field cookies() hands over for PROFILE against the server's
   last login on HOST (ONLY that cookie, when not NULL) and its thread. */
static void check_jar(const char *profile, int32_t mode, const char *host,
                      const char *only) {
  size_t i, kept = 0;
  int off_gui = 0;
  int32_t r;

  lock();
  for (i = 0; i < cookie_count; i++)
    if (cookies[i].id != JAR_ID)
      cookies[kept++] = cookies[i];
  cookie_count = kept;
  unlock();
  r = cookies_call(profile, mode, collect_full, NULL);
  if (mode != HTS_BL_PROFILE_MEMORY && unsupported("cookies", r))
    return;
  check(r == HTS_BL_RESULT_OK, "cookies() with no window answered %s",
        result_name(r));
  check_cookies_of(JAR_ID, host, only);
  lock();
  for (i = 0; i < cookie_count; i++)
    off_gui += cookies[i].id == JAR_ID && !cookies[i].on_gui;
  unlock();
  check(off_gui == 0, "cookies(): %d on_cookie call(s) ran off its thread",
        off_gui);
  /* A late on_cookie fails in this case. */
  pump_for(300);
}

/* A login a later case checks: forget() and FRESH of other profiles leave
   this MEMORY profile alone. */
static char mem_keep_sid[128];

/* A MEMORY login writes nothing to disk while its session is still open,
   which a scan after the end cannot see. */
static void memory_live(void) {
  leftovers l;
  static sess s;
  char url[600];
  int32_t r;

  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  configure(NULL, NULL, 0);
  if (open_plain(&s, HTS_BL_PROFILE_MEMORY, "bl-mem-live", url, &r) == 0) {
    fail("MEMORY: open() answered %s", result_name(r));
    return;
  }
  if (check(wait_nav(&s, "/protected"),
            "MEMORY: the live session never loaded /protected")) {
    read_leftovers(&l);
    memory_scan(&l, "while its session is open");
  }
  finish_open_session(&s);
  check_session(&s, s.result);
  api->forget("bl-mem-live", HTS_BL_PROFILE_MEMORY, 2000);
}

static void case_memory(void) {
  sess s;
  jar_list j;
  jnode *st;
  char folder[1100], host[256], url[600];
  const cookie_rec *c;
  int32_t r, forgot;
  size_t i;

  set_case("memory");
  memory_live();
  login_with_storage(HTS_BL_PROFILE_MEMORY, "bl-mem");
  read_leftovers(&mem_left);
  check(mem_left.cookie_count == N_LOGIN_COOKIES && mem_left.has_marker,
        "MEMORY: the server issued %u of %u login cookies, marker %d",
        (unsigned) mem_left.cookie_count, (unsigned) N_LOGIN_COOKIES,
        mem_left.has_marker);
  if (eng->disk_cookie == NULL)
    note("the MEMORY disk checks cover the storage marker only: %s keeps no "
         "cookie value readable on disk",
         eng->name);
  if (!eng->keep_in_named_folder)
    note("the MEMORY disk scan covers the scratch tree only: %s keeps its "
         "data under the real home folder",
         eng->name);
  r = tapi->storage("bl-mem", HTS_BL_PROFILE_MEMORY, folder, sizeof(folder));
  if (!unsupported("storage", r))
    check(r == HTS_BL_RESULT_OK && folder[0] == '\0',
          "MEMORY: storage() answered %s \"%s\", want OK \"\"", result_name(r),
          r == HTS_BL_RESULT_OK ? folder : "");
  memory_scan(&mem_left, "after the session");
  host_of(host, sizeof(host), "https_bl");
  check_jar("bl-mem", HTS_BL_PROFILE_MEMORY, host, NULL);
  r = jar_of("bl-mem-other", HTS_BL_PROFILE_MEMORY, &j);
  check(r == HTS_BL_RESULT_OK && j.calls == 0,
        "MEMORY: another MEMORY name shares the login: cookies() answered %s "
        "with%s",
        result_name(r), j.text);
  r = jar_budget("bl-mem", HTS_BL_PROFILE_MEMORY, &j, 1);
  check(r == HTS_BL_RESULT_OK && j.calls == 1,
        "cookies(): on_cookie answered 0 and still got %d call(s)", j.calls);

  /* A second MEMORY profile, which keeps its login through the others'
     forget() and FRESH. */
  url_of(url, sizeof(url), "https_bl", "/protected");
  server_reset();
  configure(url, NULL, 0);
  session(&s,
          &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                           .profile = "bl-mem-keep",
                           .url = url},
          NULL);
  c = find_cookie(s.id, "sid");
  copy(mem_keep_sid, sizeof(mem_keep_sid), c != NULL ? c->value : "");

  forgot = api->forget("bl-mem", HTS_BL_PROFILE_MEMORY, 2000);
  check(forget_ok(forgot), "MEMORY: forget() answered %s", result_name(forgot));
  r = jar_of("bl-mem", HTS_BL_PROFILE_MEMORY, &j);
  check(r == HTS_BL_RESULT_OK && j.calls == 0,
        "MEMORY: forget() left %d cookie(s):%s", j.calls, j.text);
  r = jar_of("bl-mem-keep", HTS_BL_PROFILE_MEMORY, &j);
  check(mem_keep_sid[0] != '\0' && jar_has(&j, "sid", mem_keep_sid),
        "MEMORY: forget() of bl-mem dropped the login of bl-mem-keep (got%s)",
        j.text);
  memory_scan(&mem_left, "after forget()");
  /* A reopened profile starts empty. DEFERRED may keep it BUSY a while. */
  if (forgot == HTS_BL_RESULT_OK) {
    st = reload_storage(HTS_BL_PROFILE_MEMORY, "bl-mem");
    for (i = 0; i < mem_left.cookie_count; i++)
      if (!check(!storage_saw(st, mem_left.values[i]),
                 "MEMORY: the session after forget() sent the old %s cookie",
                 mem_left.names[i]))
        break;
    check(strcmp(storage_status(st), "EMPTY") == 0,
          "MEMORY: the localStorage marker survived forget() (status %s)",
          storage_status(st));
    jfree(st);
    api->forget("bl-mem", HTS_BL_PROFILE_MEMORY, 2000);
  }
}

static int file_exists(const char *path) {
  FILE *f = fopen(path, "rb");

  if (f == NULL)
    return 0;
  fclose(f);
  return 1;
}

/* Two live sessions may share one KEEP folder. */
static void keep_shared(const char *keep) {
  static sess a, b; /* a broken backend may call them after this returns */
  int32_t r;

  configure(NULL, NULL, 0);
  if (open_plain(&a, HTS_BL_PROFILE_KEEP, keep, NULL, &r) == 0) {
    fail("KEEP: open() answered %s", result_name(r));
    return;
  }
  host_loop(host_ctx, sess_opened, &a, eng->session_ms);
  if (open_plain(&b, HTS_BL_PROFILE_KEEP, keep, NULL, &r) != 0) {
    finish_open_session(&b);
    check_session(&b, b.result);
  } else {
    fail("KEEP: open() of a second session on a live KEEP folder answered "
         "%s, want a session",
         result_name(r));
  }
  finish_open_session(&a);
  check_session(&a, a.result);
}

static void case_keep(void) {
  leftovers l;
  jar_list j;
  static sess d; /* open() may refuse it */
  char keep[1100], folder[1100], canary[1200], host[256];
  const char *control[2] = {NULL, NULL};
  const char *persist;
  jnode *st;
  FILE *f;
  size_t len;
  int32_t r, r2;

  set_case("keep");
  snprintf(keep, sizeof(keep), "%s/home/blprofiles/keep", scratch);
  login_with_storage(HTS_BL_PROFILE_KEEP, keep);
  read_leftovers(&l);
  persist = leftover(&l, "persist");
  /* The positive control: the scan finds what a KEEP profile writes. */
  control[0] = eng->disk_cookie != NULL ? leftover(&l, eng->disk_cookie)
               : l.has_marker           ? l.values[l.cookie_count]
                                        : NULL;
  if (!eng->keep_in_named_folder)
    skip("KEEP disk control: %s keeps its data under the real home folder",
         eng->name);
  else if (check(control[0] != NULL && control[0][0] != '\0',
                 "KEEP control: the server issued no %s",
                 eng->disk_cookie != NULL ? eng->disk_cookie : "marker"))
    check(host_loop(host_ctx, disk_has, (void *) control, eng->flush_ms),
          "KEEP control: the %s value is not on disk after %u ms, so the "
          "MEMORY disk check proves nothing",
          eng->disk_cookie != NULL ? eng->disk_cookie : "storage marker",
          (unsigned) eng->flush_ms);
  r = tapi->storage(keep, HTS_BL_PROFILE_KEEP, folder, sizeof(folder));
  /* WebKit reports its real store, outside the scratch tree. */
  if (!unsupported("storage", r))
    check(r == HTS_BL_RESULT_OK && is_dir(folder) &&
              (!eng->keep_in_named_folder || path_inside(folder, scratch)),
          "KEEP: storage() answered %s \"%s\", want a folder in the scratch "
          "tree",
          result_name(r), r == HTS_BL_RESULT_OK ? folder : "");
  r = jar_of(keep, HTS_BL_PROFILE_KEEP, &j);
  if (!unsupported("cookies", r))
    check(r == HTS_BL_RESULT_OK && jar_has(&j, "persist", persist),
          "KEEP: cookies() answered %s without persist=%s (got%s)",
          result_name(r), persist, j.text);
  host_of(host, sizeof(host), "https_bl");
  check_jar(keep, HTS_BL_PROFILE_KEEP, host, "persist");
  keep_shared(keep);
  st = reload_storage(HTS_BL_PROFILE_KEEP, keep);
  check(storage_saw(st, persist),
        "KEEP: the next session did not send the kept persist cookie");
  check(strcmp(storage_status(st), "PRESENT") == 0,
        "KEEP: storage marker status %s (local=%s idb=%s), want PRESENT",
        storage_status(st), storage_field(st, "local"),
        storage_field(st, "idb"));
  jfree(st);

  set_case("too-small");
  memset(folder, 'X', sizeof(folder));
  r = tapi->storage(keep, HTS_BL_PROFILE_KEEP, folder, 4);
  if (!unsupported("storage", r))
    check(r == HTS_BL_RESULT_TOO_SMALL && folder[0] == 'X' && folder[3] == 'X',
          "TOO_SMALL: storage() into 4 bytes answered %s and %s the buffer",
          result_name(r), folder[0] == 'X' ? "kept" : "wrote");
  r = tapi->storage(keep, HTS_BL_PROFILE_KEEP, folder, sizeof(folder));
  if (r == HTS_BL_RESULT_OK) {
    /* An exact fit, with a canary after it. */
    len = strlen(folder);
    memset(folder, 'X', sizeof(folder));
    r = tapi->storage(keep, HTS_BL_PROFILE_KEEP, folder, len + 1);
    check(r == HTS_BL_RESULT_OK && folder[len] == '\0' &&
              folder[len + 1] == 'X',
          "storage() into exactly %u bytes answered %s, or wrote past them",
          (unsigned) (len + 1), result_name(r));
  }

  set_case("keep");
  r = tapi->storage(keep, HTS_BL_PROFILE_KEEP, folder, sizeof(folder));
  if (r != HTS_BL_RESULT_OK)
    copy(folder, sizeof(folder), keep);
  /* A file of the suite's own in the folder tells a new folder from the old
     one. */
  snprintf(canary, sizeof(canary), "%s/blsuite-canary", folder);
  f = fopen(canary, "wb");
  if (check(f != NULL, "KEEP: could not write %s", canary))
    fclose(f);
  r = api->forget(keep, HTS_BL_PROFILE_KEEP, 2000);
  check(forget_ok(r), "KEEP: forget() answered %s", result_name(r));
  if (r == HTS_BL_RESULT_OK)
    check(!is_dir(folder), "KEEP: forget() answered OK and left %s", folder);
  r2 = HTS_BL_RESULT_NONE;
  if (r == HTS_BL_RESULT_DEFERRED &&
      open_plain(&d, HTS_BL_PROFILE_KEEP, keep, NULL, &r2) != 0) {
    check(!file_exists(canary),
          "KEEP: after forget() answered DEFERRED, open() answered a session "
          "on the old folder, want BUSY until it is gone");
    finish_open_session(&d);
  } else if (r == HTS_BL_RESULT_DEFERRED) {
    check(r2 == HTS_BL_RESULT_BUSY,
          "KEEP: after forget() answered DEFERRED, open() answered %s, want "
          "BUSY",
          result_name(r2));
  }
  r2 = jar_of(keep, HTS_BL_PROFILE_KEEP, &j);
  if (!unsupported("cookies", r2))
    check(r2 == HTS_BL_RESULT_OK && !jar_has(&j, "persist", NULL),
          "KEEP: after forget(), cookies() answered %s with%s", result_name(r2),
          j.text);
  if (r == HTS_BL_RESULT_OK) {
    st = reload_storage(HTS_BL_PROFILE_KEEP, keep);
    check(!storage_saw(st, persist),
          "KEEP: the session after forget() sent the old persist cookie");
    check(strcmp(storage_status(st), "EMPTY") == 0,
          "KEEP: the localStorage marker survived forget() (status %s)",
          storage_status(st));
    jfree(st);
  }
  api->forget(keep, HTS_BL_PROFILE_KEEP, 2000);
}

static void case_fresh(void) {
  leftovers l;
  jar_list j;
  char fresh[1100];
  const char *persist;
  jnode *st;
  size_t i;
  int32_t r;

  set_case("fresh");
  snprintf(fresh, sizeof(fresh), "%s/home/blprofiles/fresh", scratch);
  login_with_storage(HTS_BL_PROFILE_FRESH, fresh);
  read_leftovers(&l);
  persist = leftover(&l, "persist");
  r = jar_of(fresh, HTS_BL_PROFILE_FRESH, &j);
  if (!unsupported("cookies", r))
    check(r == HTS_BL_RESULT_OK && jar_has(&j, "persist", persist),
          "FRESH: cookies() answered %s without persist=%s (got%s)",
          result_name(r), persist, j.text);
  st = reload_storage(HTS_BL_PROFILE_FRESH, fresh);
  for (i = 0; i < l.cookie_count; i++)
    if (!check(!storage_saw(st, l.values[i]),
               "FRESH: the server saw the last session's %s cookie",
               l.names[i]))
      break;
  check(strcmp(storage_status(st), "EMPTY") == 0,
        "FRESH: localStorage marker survived (status %s)", storage_status(st));
  jfree(st);
  r = jar_of("bl-mem-keep", HTS_BL_PROFILE_MEMORY, &j);
  check(mem_keep_sid[0] != '\0' && jar_has(&j, "sid", mem_keep_sid),
        "FRESH: opening a FRESH profile dropped the login of the MEMORY "
        "profile bl-mem-keep (got%s)",
        j.text);
  api->forget(fresh, HTS_BL_PROFILE_FRESH, 2000);
  api->forget("bl-mem-keep", HTS_BL_PROFILE_MEMORY, 2000);
}

/* Every check the disk scans rest on: the variables and the current folder
   all point into the scratch tree. */
static void case_setup(void) {
  static const char *const vars[] = {
#ifdef _WIN32
      "LOCALAPPDATA",
      "APPDATA",
      "TMP",
      "TEMP",
      "USERPROFILE",
#else
      "HOME",
      "XDG_CONFIG_HOME",
      "XDG_DATA_HOME",
      "XDG_CACHE_HOME",
      "XDG_STATE_HOME",
      "XDG_RUNTIME_DIR",
      "TMPDIR",
#endif
      NULL};
  char cwd[1100], real_cwd[1100], real_scratch[1100];
  size_t i;

  set_case("setup");
  check(jget(ready, "number_probe") != NULL &&
            jget(ready, "number_probe")->num == 1.5,
        "the suite read the ready file's number_probe 1.5 wrong");
  for (i = 0; vars[i] != NULL; i++) {
    const char *v = getenv(vars[i]);

    check(v != NULL && path_inside(v, scratch),
          "disk check: %s is not inside the scratch folder %s", vars[i],
          scratch);
  }
  check(current_dir(cwd, sizeof(cwd)) &&
            full_path(cwd, real_cwd, sizeof(real_cwd)) &&
            full_path(scratch, real_scratch, sizeof(real_scratch)) &&
            path_inside(real_cwd, real_scratch),
        "disk check: the current folder is not inside the scratch folder %s",
        scratch);
}

static void case_redirects(void) {
  sess s;
  char url[600], done[600], other[300], final_url[600], host[256];
  static const page_want xo_pages[] = {{.origin = "http_localhost"},
                                       {.origin = "http", .redirect_only = 1}};
  static const page_want tls_pages[] = {
      {.origin = "http_bl", .redirect_only = 1}, {.origin = "https_bl"}};
  jnode *log;
  size_t i;
  int seen = 0;
  int32_t r;

  set_case("cross-origin");
  server_reset();
  url_of(url, sizeof(url), "http_localhost", "/xorigin");
  url_of(done, sizeof(done), "http_localhost", "/xorigin/home");
  configure(done, NULL, 0);
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-xo",
                               .url = url},
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON, "expected DONE_BUTTON, got %s",
        result_name(r));
  check_pages(s.id, xo_pages, 2);
  host_of(other, sizeof(other), "http");
  log = server_log();
  for (i = 0; log != NULL && i < log->count; i++) {
    const jnode *e = log->items[i];
    const char *h = jstr(e, "host");
    const jnode *ck = jget(e, "cookies");

    if (h != NULL && strncmp(h, other, strlen(other)) == 0) {
      seen++;
      check(ck != NULL && ck->count == 0,
            "a cookie of localhost reached the other origin %s", h);
    }
  }
  check(log == NULL || seen > 0, "the server logged no request to %s", other);
  jfree(log);
  api->forget("bl-xo", HTS_BL_PROFILE_MEMORY, 2000);

  set_case("http-to-https");
  server_reset();
  url_of(url, sizeof(url), "http_bl", "/to-https?next=/protected");
  url_of(done, sizeof(done), "https_bl", "/protected");
  host_of(host, sizeof(host), "https_bl");
  configure(done, NULL, 0);
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-tls",
                               .url = url},
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON, "expected DONE_BUTTON, got %s",
        result_name(r));
  check_pages(s.id, tls_pages, 2);
  info_value(s.id, "final-url", final_url, sizeof(final_url));
  check(strcmp(final_url, done) == 0, "on_info: final-url is \"%s\", want %s",
        final_url, done);
  check_login_cookies(s.id, host);
  api->forget("bl-tls", HTS_BL_PROFILE_MEMORY, 2000);

  /* A callback answering 0 takes no more. */
  set_case("takes-no-more");
  server_reset();
  url_of(url, sizeof(url), "http_bl", "/to-https?next=/protected");
  configure(done, NULL, 0);
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-budget",
                               .url = url,
                               .cookie_budget = 1,
                               .page_budget = 1},
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON, "expected DONE_BUTTON, got %s",
        result_name(r));
  check(s.cookies_taken == 1, "on_cookie answered 0 and still got %d call(s)",
        s.cookies_taken);
  if (eng->reports_redirect_sites)
    check(s.pages_taken == 1, "on_page answered 0 and still got %d call(s)",
          s.pages_taken);
  /* A 0 after the first cookie stops the harvest too. */
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-budget",
                               .url = url,
                               .cookie_budget = 2},
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON, "expected DONE_BUTTON, got %s",
        result_name(r));
  check(s.cookies_taken == 2,
        "on_cookie answered 0 at the second cookie and still got %d call(s)",
        s.cookies_taken);
  /* So does a 0 after the first page: this way crosses three sites. */
  url_of(url, sizeof(url), "http_bl", "/to-https?next=/xorigin");
  url_of(done, sizeof(done), "https_bl", "/xorigin/home");
  configure(done, NULL, 0);
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-budget",
                               .url = url,
                               .page_budget = 2},
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON, "expected DONE_BUTTON, got %s",
        result_name(r));
  if (eng->reports_redirect_sites)
    check(s.pages_taken == 2,
          "on_page answered 0 at the second page and still got %d call(s)",
          s.pages_taken);
  api->forget("bl-budget", HTS_BL_PROFILE_MEMORY, 2000);
}

static void case_logout(void) {
  sess s;
  jar_list j;
  char url[600], host[256], sid1[128] = "";
  const cookie_rec *c;
  jnode *st;
  const jnode *issued;
  size_t i;
  int32_t r;

  set_case("logout");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  configure(url, NULL, 0);
  session(&s,
          &(session_spec) {
              .mode = HTS_BL_PROFILE_MEMORY, .profile = "bl-out", .url = url},
          NULL);
  url_of(url, sizeof(url), "https_bl", "/logout");
  configure(url, NULL, 0);
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-out",
                               .url = url},
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON, "/logout: expected DONE_BUTTON, got %s",
        result_name(r));
  r = jar_of("bl-out", HTS_BL_PROFILE_MEMORY, &j);
  for (i = 0; i < N_LOGIN_COOKIES; i++)
    if (!check(r == HTS_BL_RESULT_OK &&
                   !jar_has(&j, login_cookies[i].name, NULL),
               "/logout: cookie(s)%s survived the deletion", j.text))
      break;
  api->forget("bl-out", HTS_BL_PROFILE_MEMORY, 2000);

  /* After /expire the next session logs in again, and the new values win. */
  set_case("expire");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  configure(url, NULL, 0);
  session(&s,
          &(session_spec) {
              .mode = HTS_BL_PROFILE_MEMORY, .profile = "bl-exp", .url = url},
          NULL);
  c = find_cookie(s.id, "sid");
  copy(sid1, sizeof(sid1), c != NULL ? c->value : "");
  jfree(server_json("/expire"));
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-exp",
                               .url = url},
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON,
        "the session after /expire: expected DONE_BUTTON, got %s",
        result_name(r));
  st = server_json("/state");
  issued = jget(last_issued(st), "cookies");
  c = find_cookie(s.id, "sid");
  check(logins_of(st) == 2,
        "the session after /expire did not log in again (%d login(s), want 2)",
        logins_of(st));
  check(c != NULL && jstr(issued, "sid") != NULL &&
            strcmp(c->value, jstr(issued, "sid")) == 0 &&
            strcmp(c->value, sid1) != 0,
        "after a new login the harvest has sid %s, the server set %s",
        c != NULL ? c->value : "(none)",
        jstr(issued, "sid") != NULL ? jstr(issued, "sid") : "(none)");
  jfree(st);
  host_of(host, sizeof(host), "https_bl");
  check_login_cookies(s.id, host);
  api->forget("bl-exp", HTS_BL_PROFILE_MEMORY, 2000);
}

/* A cookie that expired in the browser is no cookie: neither the harvest nor
   cookies() hands it over. */
static void case_expired(void) {
  /* A loaded host can reach /protected after a 1 s cookie expired, so a run
     that never sent it retries once with 4 s. */
  static const int ages[] = {1, 4};
  sess s;
  jar_list j;
  jnode *st;
  const char *v;
  char url[600], path[80];
  int32_t r;
  int k, sent = 0;

  set_case("expired");
  for (k = 0; k < 2 && !sent; k++) {
    server_reset();
    snprintf(path, sizeof(path),
             "/login?next=%%2Fprotected&scenario=shortlived%%3D%d", ages[k]);
    url_of(url, sizeof(url), "https_bl", path);
    configure(NULL, NULL, 0);
    /* The suite waits 1.5 s past the cookie's life before it closes. */
    r = session(&s,
                &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                                 .profile = "bl-expired",
                                 .url = url,
                                 .action = ACT_CLOSE,
                                 .path = "/protected",
                                 .close_mode = HTS_BL_CLOSE_HARVEST,
                                 .delay_ms = ages[k] * 1000 + 1500},
                NULL);
    st = server_json("/state");
    v = jstr(last_issued(st), "shortlived");
    sent = v != NULL && path_saw(st, "/protected", v);
    jfree(st);
    if (!sent && k == 0)
      api->forget("bl-expired", HTS_BL_PROFILE_MEMORY, 2000);
  }
  check(r == HTS_BL_RESULT_DONE_HOST, "expected DONE_HOST, got %s",
        result_name(r));
  info_value(s.id, "final-url", url, sizeof(url));
  check(url_path_is(url, "/protected"),
        "on_info: final-url is \"%s\" at the end of a DONE_HOST session, want "
        "the /protected page",
        url);
  check(sent, "the browser never sent the short-lived cookie, so this case "
              "proves nothing");
  check(count_cookie(s.id, "shortlived") == 0,
        "on_cookie handed over the expired cookie shortlived");
  r = jar_of("bl-expired", HTS_BL_PROFILE_MEMORY, &j);
  check(r == HTS_BL_RESULT_OK && !jar_has(&j, "shortlived", NULL),
        "cookies() answered %s with the expired cookie shortlived (got%s)",
        result_name(r), j.text);
  api->forget("bl-expired", HTS_BL_PROFILE_MEMORY, 2000);
}

/* A NULL profile is the backend's one default, so two sessions share it. */
static void case_default_profile(void) {
  sess s;
  jar_list j;
  char url[600];
  jnode *st;
  size_t log_mark;
  int32_t r;

  set_case("default-profile");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  configure(url, NULL, 0);
  r = session(&s, &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY, .url = url},
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON,
        "a session with a NULL profile: expected DONE_BUTTON, got %s",
        result_name(r));
  log_mark = log_length();
  r = session(&s, &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY, .url = url},
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON,
        "a second session with a NULL profile: expected DONE_BUTTON, got %s",
        result_name(r));
  st = server_json("/state");
  check(logins_of(st) == 1,
        "the second session with a NULL profile logged in again, so the "
        "default profile is not shared (%d login(s); the first /protected "
        "after the first session %s)",
        logins_of(st), protected_sid_after(log_mark));
  jfree(st);
  r = jar_of(NULL, HTS_BL_PROFILE_MEMORY, &j);
  check(r == HTS_BL_RESULT_OK && jar_has(&j, "sid", NULL),
        "cookies(NULL) answered %s without the default profile's sid (got%s)",
        result_name(r), j.text);
  r = api->forget(NULL, HTS_BL_PROFILE_MEMORY, 2000);
  check(forget_ok(r), "forget(NULL) answered %s", result_name(r));
  r = jar_of(NULL, HTS_BL_PROFILE_MEMORY, &j);
  check(r == HTS_BL_RESULT_OK && !jar_has(&j, "sid", NULL),
        "forget(NULL) left the default profile's login: cookies(NULL) "
        "answered %s with%s",
        result_name(r), j.text);

  /* The same for KEEP: forget(NULL) drops the default folder's login. */
  r = session(&s, &(session_spec) {.mode = HTS_BL_PROFILE_KEEP, .url = url},
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON,
        "a KEEP session with a NULL profile: expected DONE_BUTTON, got %s",
        result_name(r));
  r = api->forget(NULL, HTS_BL_PROFILE_KEEP, 2000);
  check(forget_ok(r), "forget(NULL) of KEEP answered %s", result_name(r));
  r = jar_of(NULL, HTS_BL_PROFILE_KEEP, &j);
  if (!unsupported("cookies", r))
    check(r == HTS_BL_RESULT_OK && !jar_has(&j, "sid", NULL),
          "forget(NULL) of KEEP left the default folder's login: cookies(NULL) "
          "answered %s with%s",
          result_name(r), j.text);
}

/* open() copies the whole request, and every callback but on_finished may be
   NULL. The host scribbles over its strings once open() returns. */
static void case_request(void) {
  static const char *const words[] = {"Title", "Go",  "Done",  "Clear",
                                      "Help",  "TLS", "Crash", "Message"};
  hts_browser_login_request req;
  sess s;
  jar_list j;
  char url[600], profile[32], text_buf[8][16];
  const char *texts[8];
  hts_browser_login_id id;
  int32_t r = HTS_BL_RESULT_NONE;
  size_t i;

  set_case("request");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  configure(url, NULL, 0);
  copy(profile, sizeof(profile), "bl-request");
  for (i = 0; i < 8; i++) {
    copy(text_buf[i], sizeof(text_buf[i]), words[i]);
    texts[i] = i == HTS_BL_TEXT_HELP ? NULL : text_buf[i];
  }
  memset(&s, 0, sizeof(s));
  memset(&req, 0, sizeof(req));
  req.size = sizeof(req);
  req.profile_mode = HTS_BL_PROFILE_MEMORY;
  req.url = url;
  req.profile = profile;
  req.texts = texts;
  req.text_count = 8;
  req.ctx = &s;
  req.on_finished = cb_finished;
  id = bl_open(&req, &r);
  memset(url, 'Z', strlen(url));
  memset(profile, 'Z', strlen(profile));
  for (i = 0; i < 8; i++) {
    memset(text_buf[i], 'Z', strlen(text_buf[i]));
    texts[i] = "ZZZ";
  }
  if (!check(id != 0, "open() with only on_finished set answered %s",
             result_name(r)))
    return;
  lock();
  s.id = id;
  unlock();
  host_loop(host_ctx, sess_finished, &s, eng->session_ms);
  check(sess_finished(&s) && s.result == HTS_BL_RESULT_DONE_BUTTON,
        "a request with only on_finished and a texts table ended %s, want "
        "DONE_BUTTON",
        sess_finished(&s) ? result_name(s.result) : "never");
  finish_open_session(&s);
  check(saw_nav_done(id, "/protected"),
        "the session never loaded the URL open() got: open() must copy it");
  r = jar_of("bl-request", HTS_BL_PROFILE_MEMORY, &j);
  check(jar_has(&j, "sid", NULL),
        "cookies() of the profile open() got has no sid: open() must copy "
        "the profile name (got%s)",
        j.text);
  api->forget("bl-request", HTS_BL_PROFILE_MEMORY, 2000);
}

/* With no fixed size from configure(), the request's size applies. */
static void case_window_size(void) {
  sess s;
  char url[600];
  int32_t r;

  set_case("window-size");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  configure_sized(url, NULL, 0, 0, 0);
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-size",
                               .url = url,
                               .width = 560,
                               .height = 360,
                               .want_size = "560x360"},
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON, "expected DONE_BUTTON, got %s",
        result_name(r));
  api->forget("bl-size", HTS_BL_PROFILE_MEMORY, 2000);
}

static int server_saw_login(void *arg) {
  jnode *st;
  const jnode *n;
  int seen;

  (void) arg;
  /* The server logs each poll, and check_log_header() parses the whole log. */
  sleep_ms(20);
  st = server_json("/state");
  n = jget(jget(st, "hits"), "/login");
  seen = n != NULL && n->type == J_NUM && n->num > 0;
  jfree(st);
  return seen;
}

/* configure() checks the config's size and copies it. NULL restores the
   defaults: no trace, no automation and the engine's own User-Agent. */
static void case_configure(void) {
  struct {
    hts_browser_login_test_config c;
    char tail[32];
  } big;

  hts_browser_login_test_config undersized;
  sess s;
  char url[600], ua[600];
  int stale;
  int32_t r;
  hts_browser_login_id id;

  set_case("configure");
  memset(&undersized, 0, sizeof(undersized));
  undersized.size = (uint32_t) HTS_BL_TEST_CONFIG_SIZE_1 - 1;
  r = tapi->configure(&undersized);
  check(r == HTS_BL_RESULT_BAD_REQUEST,
        "BAD_REQUEST: configure() with a size below ABI 1 answered %s",
        result_name(r));
  memset(&big, 0, sizeof(big));
  big.c.size = (uint32_t) sizeof(big);
  r = tapi->configure(&big.c);
  check(r == HTS_BL_RESULT_OK,
        "configure() with a config %u bytes long, above the ABI 1 size, "
        "answered %s",
        (unsigned) sizeof(big), result_name(r));

  configure(NULL, NULL, 0);
  lock();
  stale = th.stale;
  th.ctx = &th; /* no configured trace context: every trace is stale */
  unlock();
  r = tapi->configure(NULL);
  check(r == HTS_BL_RESULT_OK, "configure(NULL) answered %s", result_name(r));
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  id = open_plain(&s, HTS_BL_PROFILE_MEMORY, "bl-defaults", url, &r);
  if (!check(id != 0, "open() answered %s", result_name(r)))
    return;
  s.unconfigured = 1;
  /* With no automation, the session waits on the login form. */
  check(host_loop(host_ctx, server_saw_login, NULL, eng->session_ms),
        "after configure(NULL), the session never reached /login");
  api->close(s.id, HTS_BL_CLOSE_HARVEST);
  host_loop(host_ctx, sess_finished, &s, eng->session_ms);
  check(sess_finished(&s) && s.result == HTS_BL_RESULT_DONE_HOST,
        "after configure(NULL), close(HARVEST) ended the session %s",
        sess_finished(&s) ? result_name(s.result) : "never");
  finish_open_session(&s);
  check_session(&s, s.result);
  lock();
  stale = th.stale - stale;
  unlock();
  check(stale == 0 && count_trace(s.id, HTS_BL_EV_OPEN, NULL) == 0,
        "configure(NULL) kept on_trace: %d trace(s) came", stale);
  info_value(s.id, "user-agent", ua, sizeof(ua));
  check(strcmp(ua, SUITE_UA) != 0, "configure(NULL) kept the User-Agent %s",
        SUITE_UA);
  check_log_header("user_agent", SUITE_UA, LOG_NOT);
  api->forget("bl-defaults", HTS_BL_PROFILE_MEMORY, 2000);
  configure(NULL, NULL, 0);
}

/* run() and cookies() answer NO_RUNTIME like open(), and call nothing. */
static void refused_absent(const char *why) {
  hts_browser_login_request req;
  sess *s = refusable();
  int32_t r;

  s->self_close_on_open = 1;
  request_init(&req, s, HTS_BL_PROFILE_MEMORY, "bl-absent", NULL);
  r = run_req(&req);
  check(r == HTS_BL_RESULT_NO_RUNTIME, "%s: run() answered %s, want NO_RUNTIME",
        why, result_name(r));
  r = cookies_call("bl-absent", HTS_BL_PROFILE_MEMORY, cb_cookie, refusable());
  check(r == HTS_BL_RESULT_NO_RUNTIME,
        "%s: cookies() answered %s, want NO_RUNTIME", why, result_name(r));
  /* A late callback of the refused calls would come while the host pumps. */
  pump_for(300);
}

static void case_absent_forced(void) {
  hts_browser_login_request req;
  sess *s = refusable();
  int32_t r = HTS_BL_RESULT_NONE;
  hts_browser_login_id id;

  set_case("force-absent");
  if (configure(NULL, NULL, 1) != HTS_BL_RESULT_OK)
    return;
  check(api->available(NULL, 0) == 0,
        "NO_RUNTIME: available() answered 1 under force_absent");
  request_init(&req, s, HTS_BL_PROFILE_MEMORY, "bl-absent", NULL);
  id = open_req(&req, &r);
  if (id != 0)
    api->close(id, HTS_BL_CLOSE_DISCARD);
  check(id == 0 && r == HTS_BL_RESULT_NO_RUNTIME,
        "NO_RUNTIME: open() under force_absent answered %s", result_name(r));
  if (id == 0)
    refused_absent("NO_RUNTIME under force_absent");
  if (id != 0) {
    s->id = id;
    finish_open_session(s);
  }
  configure(NULL, NULL, 0);
  check(api->available(NULL, 0) == 1,
        "available() still answers 0 once force_absent is cleared");
}

static void case_absent_env(void) {
  hts_browser_login_request req;
  sess *s = refusable();
  int32_t r = HTS_BL_RESULT_NONE;
  int avail;
  hts_browser_login_id id;

  set_case("runtime-absent");
  avail = api->available(NULL, 0);
  request_init(&req, s, HTS_BL_PROFILE_MEMORY, "bl-absent", NULL);
  id = open_req(&req, &r);
  if (id != 0) {
    s->id = id;
    finish_open_session(s);
  }
  if (avail == 1 && eng->absent_may_be_available)
    check(id == 0 && r == HTS_BL_RESULT_NO_BROWSER,
          "runtime absent: available() answered 1, so open() must answer "
          "NO_BROWSER, got %s",
          id != 0 ? "a session" : result_name(r));
  else
    check(avail == 0 && id == 0 && r == HTS_BL_RESULT_NO_RUNTIME,
          "runtime absent: available() answered %d and open() %s, want 0 "
          "and NO_RUNTIME",
          avail, id != 0 ? "a session" : result_name(r));
  if (id == 0 && !(avail == 1 && eng->absent_may_be_available))
    refused_absent("runtime absent");
  note("runtime absent: available() answered %d and open() %s", avail,
       id != 0 ? "a session" : result_name(r));
}

static void case_accept_language(void) {
  sess s;
  char url[600];
  int32_t r;

  set_case("accept-language");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/login");
  if (configure(url, "fr-FR", 0) != HTS_BL_RESULT_OK) {
    configure(NULL, NULL, 0);
    return;
  }
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-lang",
                               .url = url},
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON, "expected DONE_BUTTON, got %s",
        result_name(r));
  check_log_header("accept_language", "fr-FR", LOG_FIRST_TAG);
  api->forget("bl-lang", HTS_BL_PROFILE_MEMORY, 2000);
  configure(NULL, NULL, 0);
}

static void case_screenshot(void) {
  hts_browser_login_request req;
  sess s;
  char png[1100], url[600];
  unsigned char magic[8] = {0};
  FILE *f;
  int32_t r = HTS_BL_RESULT_NONE;
  hts_browser_login_id id;

  set_case("screenshot");
  configure(NULL, NULL, 0);
  url_of(url, sizeof(url), "https_bl", "/");
  memset(&s, 0, sizeof(s));
  request_init(&req, &s, HTS_BL_PROFILE_MEMORY, "bl-shot", url);
  id = bl_open(&req, &r);
  if (!check(id != 0, "open() answered %s", result_name(r)))
    return;
  check(!sess_opened(&s), "open() ran on_open before it returned");
  snprintf(png, sizeof(png), "%s/shot.png", scratch);
  r = tapi->screenshot(id, png);
  if (!unsupported("screenshot", r) &&
      check(r == HTS_BL_RESULT_OK, "screenshot() answered %s",
            result_name(r))) {
    f = fopen(png, "rb");
    if (f != NULL) {
      if (fread(magic, 1, 8, f) != 8)
        magic[0] = 0;
      fclose(f);
    }
    check(memcmp(magic, "\x89PNG\r\n\x1a\n", 8) == 0,
          "screenshot() wrote no PNG");
  }
  api->close(id, HTS_BL_CLOSE_DISCARD);
  host_loop(host_ctx, sess_finished, &s, eng->session_ms);
  check(sess_finished(&s) && s.result == HTS_BL_RESULT_DISCARDED,
        "the screenshot session never ended as DISCARDED (%s)",
        result_name(s.result));
  if (sess_finished(&s))
    check_session(&s, s.result);
  api->forget("bl-shot", HTS_BL_PROFILE_MEMORY, 2000);
}

static void untriggerable(void) {
  set_case("results");
  skip("NO_WINDOW, NO_BROWSER and DEFERRED have no generic trigger");
#ifndef _WIN32
  skip("NO_APARTMENT is Windows only");
#endif
}

static char *read_file(const char *path) {
  FILE *f = fopen(path, "rb");
  char *buf = NULL;
  long n;

  if (f == NULL)
    return NULL;
  if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) >= 0 &&
      fseek(f, 0, SEEK_SET) == 0 && (buf = malloc((size_t) n + 1)) != NULL) {
    if (fread(buf, 1, (size_t) n, f) == (size_t) n) {
      buf[n] = '\0';
    } else {
      free(buf);
      buf = NULL;
    }
  }
  fclose(f);
  return buf;
}

/* Points the runtime variables at an empty folder. */
static int empty_runtime(void) {
  char empty[1100], exe[1200];

  set_case("runtime-absent");
  snprintf(empty, sizeof(empty), "%s/empty-runtime", scratch);
  snprintf(exe, sizeof(exe), "%s/QtWebEngineProcess", empty);
  if (!check(make_dir(empty) || is_dir(empty),
             "could not make the empty runtime folder %s", empty))
    return 0;
  /* WebView2 names a folder, and Qt the helper program inside one. */
  return check(set_env("WEBVIEW2_BROWSER_EXECUTABLE_FOLDER", empty) &&
                   set_env("QTWEBENGINEPROCESS_PATH", exe),
               "could not set the runtime variables");
}

int blsuite_run(const hts_browser_login_api *api_table,
                const hts_browser_login_test_api *test_table,
                blsuite_host_loop_fn loop, void *loop_ctx,
                const blsuite_options *options) {
  const char *script_path;
  char *line;
  size_t i;

  if (api_table == NULL || test_table == NULL || loop == NULL ||
      options == NULL || options->ready_file == NULL ||
      options->scratch == NULL || options->engine == NULL)
    return -1;
  for (i = 0; i < sizeof(engines) / sizeof(engines[0]); i++)
    if (strcmp(engines[i].name, options->engine) == 0)
      eng = &engines[i];
  if (eng == NULL)
    return -1;
  for (i = 0; options->skip_cases != NULL && options->skip_cases[i] != NULL;
       i++) {
    const char *const *p = host_skippable;

    while (*p != NULL && strcmp(*p, options->skip_cases[i]) != 0)
      p++;
    if (*p == NULL)
      return -1;
  }
  api = api_table;
  tapi = test_table;
  host_loop = loop;
  host_ctx = loop_ctx;
  opt = options;
  copy(scratch, sizeof(scratch), options->scratch);
  suite_start = time(NULL) - 2;
  lock_init();
  gui = self_tid();
#ifdef _WIN32
  {
    WSADATA wsa;

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
      return -1;
  }
#endif
  line = read_file(options->ready_file);
  ready = jparse(line);
  free(line);
  script_path = jstr(ready, "automation_script");
  automation = script_path != NULL ? read_file(script_path) : NULL;
  if (ready == NULL || automation == NULL || !srv_init(jstr(ready, "http"))) {
    jfree(ready);
    free(automation);
    return -1;
  }

  if (!case_abi()) {
    /* The tables cannot be called safely. */
  } else if (options->absent_leg) {
    if (!eng->has_runtime_folder_var) {
      set_case("runtime-absent");
      skip("%s has no runtime folder variable", eng->name);
    } else if (empty_runtime()) {
      case_absent_env();
    }
  } else {
    static void (*const cases[])(void) = {
        case_setup,         case_bad_request,     case_done,
        case_window,        case_host_close,      case_browser_gone,
        case_crash,         case_reentrancy,      case_forget_live,
        case_two_sessions,  case_queued_close,    case_memory,
        case_keep,          case_fresh,           case_redirects,
        case_logout,        case_expired,         case_default_profile,
        case_request,       case_window_size,     case_configure,
        case_absent_forced, case_accept_language, case_screenshot,
        case_popup,         case_popup_refused,   untriggerable};

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      cases[i]();
      log_clear();
    }
    if (mem_left.needles[0] != NULL) {
      set_case("memory");
      memory_scan(&mem_left, "at the end of the run");
    }
  }
  tapi->configure(NULL);
  set_case("log");
  if (ck.last != 0)
    pump_for(300);
  check(events_dropped == 0 && cookies_dropped == 0 && used_count < MAX_IDS &&
            ticket_count < MAX_TICKETS && ended_count < MAX_IDS,
        "the suite's logs overflowed: %d event(s) and %d cookie(s) dropped, "
        "%u ids, %u tickets",
        events_dropped, cookies_dropped, (unsigned) used_count,
        (unsigned) ticket_count);
  check(th.stale == 0,
        "on_trace came %d time(s) with the trace_ctx of an earlier "
        "configure()",
        th.stale);
  set_case("summary");
  {
    char text[128];
    int n;

    report_lock();
    n = failures;
    snprintf(text, sizeof(text), "%d failure(s), %d skip(s)", failures, skips);
    if (pending_dropped > 0)
      snprintf(text + strlen(text), sizeof(text) - strlen(text),
               ", %d line(s) not shown", pending_dropped);
    report_unlock();
    deliver_line(n > 0 ? BLSUITE_FAIL : BLSUITE_PASS, "summary", text, 0);
    jfree(ready);
    free(automation);
    return n;
  }
}
