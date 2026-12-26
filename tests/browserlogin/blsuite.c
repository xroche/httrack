/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2026 Xavier Roche and other contributors */
/* The conformance suite for the browser login API, declared in blsuite.h. It
   drives one backend against the shared test server, blserver.py. It needs C99,
   libc and the OS's threads, sockets and folder calls, so a GUI can build it
   from its httrack clone with nothing else. */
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
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#endif

#include "blsuite.h"

/* The User-Agent the suite configures, checked in on_info and on the wire. */
#define SUITE_UA "blsuite/1"
/* A session that has not ended after this long is closed by the suite. */
#define DEADLINE_MS 15000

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

static CRITICAL_SECTION lock_cs;

static void lock_init(void) { InitializeCriticalSection(&lock_cs); }

static void lock(void) { EnterCriticalSection(&lock_cs); }

static void unlock(void) { LeaveCriticalSection(&lock_cs); }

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

static pthread_mutex_t lock_mx = PTHREAD_MUTEX_INITIALIZER;

static void lock_init(void) {}

static void lock(void) { pthread_mutex_lock(&lock_mx); }

static void unlock(void) { pthread_mutex_unlock(&lock_mx); }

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
  size_t count;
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
  const char *p = *pp + 1;
  char *out = malloc(strlen(p) + 1);
  size_t len = 0;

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
  jnode **items = realloc(node->items, (node->count + 1) * sizeof(*items));

  if (items == NULL)
    return 0;
  node->items = items;
  if (node->type == J_OBJ) {
    char **keys = realloc(node->keys, (node->count + 1) * sizeof(*keys));

    if (keys == NULL)
      return 0;
    node->keys = keys;
    node->keys[node->count] = key;
  }
  node->items[node->count++] = item;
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
    char *end;

    node->type = J_NUM;
    node->num = strtod(p, &end);
    if (end == p)
      goto bad;
    p = end;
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

/* Member KEY of an object, or NULL. */
static const jnode *jget(const jnode *obj, const char *key) {
  size_t i;

  if (obj == NULL || obj->type != J_OBJ)
    return NULL;
  for (i = 0; i < obj->count; i++)
    if (strcmp(obj->keys[i], key) == 0)
      return obj->items[i];
  return NULL;
}

/* The string member KEY of an object, or NULL. */
static const char *jstr(const jnode *obj, const char *key) {
  const jnode *v = jget(obj, key);

  return v != NULL && v->type == J_STR ? v->str : NULL;
}

/* The test server, reached over plain http on the IPv4 loopback. */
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

/* GET of PATH on the server. Returns the body of a 200 (the caller frees it),
   or NULL. */
static char *srv_get(const char *path) {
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
      grown = realloc(data, cap + 65536);
      if (grown == NULL)
        goto out;
      data = grown;
      cap += 65536;
    }
    n = (int) recv(fd, data + len, (int) (cap - len - 1), 0);
    if (n <= 0)
      break;
    len += (size_t) n;
  }
  if (data == NULL)
    goto out;
  data[len] = '\0';
  sep = strstr(data, "\r\n\r\n");
  if (sep != NULL && strncmp(data, "HTTP/1.", 7) == 0 && len > 12 &&
      atoi(data + 9) == 200 && (body = malloc(strlen(sep + 4) + 1)) != NULL)
    memcpy(body, sep + 4, strlen(sep + 4) + 1);
out:
  free(data);
  bl_closesock(fd);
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

/* Run state. */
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
  int disk_scan;     /* the engine writes only under the scratch variables */
  uint32_t flush_ms; /* how long a KEEP profile may take to reach the disk */
  int script_close;  /* window.close() from the page ends as DONE_WINDOW */
  int kill_children; /* the browser runs as child processes of the host */
} engine;

static const char *const none[] = {NULL};
static const char *const wk_skips[] = {"crash_renderer", "accept_language",
                                       NULL};
/* Chromium refuses window.close() after a navigation, and only the fake and
   WebView2 run the browser as children of the host process. WebKit ignores
   $HOME (its networking process gets no environment), so no disk scan sees
   it. */
static const engine engines[] = {
    {.name = "fake",
     .unsupported = none,
     .reports_redirect_sites = 1,
     .has_runtime_folder_var = 1,
     .disk_cookie = "sid",
     .disk_scan = 1,
     .flush_ms = 3000,
     .script_close = 1,
     .kill_children = 1},
    {.name = "webview2",
     .unsupported = none,
     .reports_redirect_sites = 1,
     .has_runtime_folder_var = 1,
     .disk_scan = 1,
     .flush_ms = 45000,
     .kill_children = 1},
    {.name = "qt",
     .unsupported = none,
     .samesite_unknown = 1,
     .has_runtime_folder_var = 1,
     .absent_may_be_available = 1,
     .disk_scan = 1,
     .flush_ms = 45000},
    {.name = "wkwebview",
     .unsupported = wk_skips,
     .reports_redirect_sites = 1,
     .flush_ms = 45000},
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
  int32_t secure, http_only, host_only, same_site;
  int64_t expires;
  uint32_t size;
} cookie_rec;

#define MAX_EVENTS 8192
#define MAX_COOKIES 512
#define MAX_IDS 1024
static event events[MAX_EVENTS];
static size_t event_count;
static int events_dropped;
static cookie_rec cookies[MAX_COOKIES];
static size_t cookie_count;
static int cookies_dropped;
static hts_browser_login_id used_ids[MAX_IDS];
static size_t used_count;

static const engine *eng;
static const hts_browser_login_api *api;
static const hts_browser_login_test_api *tapi;
static blsuite_host_loop_fn host_loop;
static void *host_ctx;
static const blsuite_options *opt;
static bl_tid gui;
static int failures;
static char scratch[1024];
static jnode *ready;
static char *automation;
static char cur_case[64];

/* What the suite's own trace handler does, per case. */
static struct {
  int in_my_open; /* the suite is inside its own open() */
  int probe_open; /* try open() from an on_trace inside open() */
  int probed, probe_result;
  const char *crash_on; /* crash_renderer() at NAV_DONE of this path */
  int32_t crash_result; /* the helper reads it, so under the lock */
} th;

static hts_browser_login_test_config config;

static void emit(const char *verdict, int line, const char *fmt, va_list ap) {
  char text[1200];

  vsnprintf(text, sizeof(text), fmt, ap);
  if (opt->report != NULL) {
    opt->report(opt->report_ctx, verdict, cur_case, text, line);
  } else {
    printf("%s %s: %s [blsuite.c:%d]\n", verdict, cur_case, text, line);
    fflush(stdout);
  }
}

static int check_at(int line, int ok, const char *fmt, ...) {
  va_list ap;

  if (ok)
    return 1;
  va_start(ap, fmt);
  emit("FAIL", line, fmt, ap);
  va_end(ap);
  failures++;
  return 0;
}

static void say_at(int line, const char *verdict, const char *fmt, ...) {
  va_list ap;

  va_start(ap, fmt);
  emit(verdict, line, fmt, ap);
  va_end(ap);
}

#define check(ok, ...) check_at(__LINE__, (ok) != 0, __VA_ARGS__)
#define fail(...) check_at(__LINE__, 0, __VA_ARGS__)
#define skip(...) say_at(__LINE__, "SKIP", __VA_ARGS__)
#define note(...) say_at(__LINE__, "NOTE", __VA_ARGS__)

static void set_case(const char *name) {
  copy(cur_case, sizeof(cur_case), name);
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
      say_at(line, "SKIP", "%s answered UNSUPPORTED, allowed for %s", call,
             eng->name);
      return 1;
    }
  check_at(line, 0,
           "%s answered UNSUPPORTED outside the %s row of allowed skips", call,
           eng->name);
  return 1;
}

#define unsupported(call, result) unsupported_at(__LINE__, call, result)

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
  int early; /* a callback came before on_open */
  void (*on_open_hook)(struct sess *);
  void (*on_finished_hook)(struct sess *);
  struct helper *helper;
} sess;

static void HTS_BL_CALL cb_open(void *ctx, hts_browser_login_id id) {
  sess *s = ctx;
  size_t i;
  int ended_early;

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
}

static void HTS_BL_CALL cb_help(void *ctx, hts_browser_login_id id) {
  (void) ctx;
  record(K_HELP, id, 0, 0, NULL, NULL);
}

static void HTS_BL_CALL cb_clear(void *ctx, hts_browser_login_id id,
                                 const hts_browser_login_cookie *const *c,
                                 size_t n) {
  (void) ctx;
  (void) c;
  record(K_CLEAR, id, (int32_t) n, 0, NULL, NULL);
}

static void HTS_BL_CALL cb_info(void *ctx, const char *key, const char *value) {
  sess *s = ctx;

  s->early |= !s->opened;
  record(K_INFO, s->id, 0, 0, key, value);
}

static int32_t HTS_BL_CALL cb_page(void *ctx, const char *site) {
  sess *s = ctx;

  s->early |= !s->opened;
  record(K_PAGE, s->id, 0, 0, site, NULL);
  s->pages_taken++;
  return s->page_budget <= 0 || s->pages_taken < s->page_budget;
}

static int32_t HTS_BL_CALL cb_cookie(void *ctx,
                                     const hts_browser_login_cookie *c) {
  sess *s = ctx;

  s->early |= !s->opened;
  record(K_COOKIE, s->id, 0, 0, c->name, c->value);
  lock();
  if (cookie_count < MAX_COOKIES) {
    cookie_rec *r = &cookies[cookie_count++];

    memset(r, 0, sizeof(*r));
    r->id = s->id;
    r->size = c->size;
    copy(r->name, sizeof(r->name), c->name);
    copy(r->value, sizeof(r->value), c->value);
    copy(r->domain, sizeof(r->domain), c->domain);
    copy(r->path, sizeof(r->path), c->path);
    r->secure = c->secure;
    r->http_only = c->http_only;
    r->host_only = c->host_only;
    r->same_site = c->same_site;
    r->expires = c->expires;
  } else {
    cookies_dropped++;
  }
  unlock();
  s->cookies_taken++;
  return s->cookie_budget <= 0 || s->cookies_taken < s->cookie_budget;
}

static void HTS_BL_CALL cb_finished(void *ctx, hts_browser_login_id id,
                                    int32_t result) {
  sess *s = ctx;

  s->early |= !s->opened;
  record(K_FINISHED, id, result, 0, NULL, NULL);
  lock();
  s->result = result;
  s->finished++;
  unlock();
  if (s->on_finished_hook != NULL)
    s->on_finished_hook(s);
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
}

/* Most navigation traces one session may log, so a looping one cannot starve
   the sessions after it. */
#define MAX_NAV_TRACES 512

static void HTS_BL_CALL cb_trace(void *ctx, hts_browser_login_id id, int32_t ev,
                                 const char *url, int32_t status,
                                 const char *detail) {
  static hts_browser_login_id nav_id;
  static size_t nav_count;
  int noisy = ev == HTS_BL_EV_NAV_START || ev == HTS_BL_EV_NAV_DONE ||
              ev == HTS_BL_EV_COOKIE;

  (void) ctx;
  lock();
  if (noisy && id != nav_id) {
    nav_id = id;
    nav_count = 0;
  }
  if (noisy && ++nav_count > MAX_NAV_TRACES) {
    events_dropped++;
    noisy = -1;
  }
  unlock();
  if (noisy != -1)
    record(K_TRACE, id, ev, status, url, detail);
  if (th.probe_open && th.in_my_open && !th.probed) {
    hts_browser_login_request req;
    static sess probe;
    int32_t r = HTS_BL_RESULT_NONE;
    hts_browser_login_id nid;

    th.probed = 1;
    memset(&probe, 0, sizeof(probe));
    request_init(&req, &probe, HTS_BL_PROFILE_MEMORY, "bl-probe", NULL);
    nid = api->open(&req, &r);
    th.probe_result = nid == 0 ? r : -1;
    if (nid != 0)
      api->close(nid, HTS_BL_CLOSE_DISCARD);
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

static int32_t configure(const char *done, const char *lang, int absent) {
  int32_t r;

  memset(&config, 0, sizeof(config));
  config.size = sizeof(config);
  config.on_trace = cb_trace;
  config.force_absent = absent;
  config.automation_script = automation;
  config.done_url_prefix = done;
  config.accept_language = lang;
  config.user_agent = SUITE_UA;
  config.width = 800;
  config.height = 600;
  r = tapi->configure(&config);
  if (r != HTS_BL_RESULT_OK &&
      !unsupported(lang != NULL ? "accept_language" : "configure", r))
    fail("configure() answered %s", result_name(r));
  return r;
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

static int saw_nav_done(hts_browser_login_id id, const char *path) {
  size_t i;
  int found = 0;

  lock();
  for (i = 0; i < event_count && !found; i++)
    found = events[i].kind == K_TRACE && events[i].code == HTS_BL_EV_NAV_DONE &&
            (events[i].status == 200 || events[i].status == -1) &&
            events[i].id == id && url_path_is(events[i].text, path);
  unlock();
  return found;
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
#else
  /* Linux /proc; elsewhere nothing is found, so a row that kills must not run
     there. */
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
#endif
  return killed;
}

/* What the helper thread does once the session's page loads. */
enum { ACT_NONE, ACT_CLOSE, ACT_KILL, ACT_WAIT_CRASH, ACT_WAIT_STORAGE };

/* The other thread each session gets: it acts on a page load when asked, and
   closes a session that outlives DEADLINE_MS. */
typedef struct helper {
  sess *s;
  int action;
  const char *path; /* the NAV_DONE of this path triggers the action */
  int32_t mode;
  int acted, killed, timed_out;
  int close_returned; /* read by the GUI thread, so under the lock */
} helper;

static void helper_main(void *arg) {
  helper *h = arg;
  hts_browser_login_id id = 0;
  int i, finished = 0;

  for (i = 0; i < DEADLINE_MS / 10; i++) {
    lock();
    id = h->s->id;
    finished = h->s->finished;
    unlock();
    if (finished)
      return;
    if (h->action != ACT_NONE && !h->acted && id != 0 &&
        saw_nav_done(id, h->path)) {
      int ready_to_act = 1;

      if (h->action == ACT_WAIT_CRASH) {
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
          api->close(id, h->mode);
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

/* The six origins the server listens on. */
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

/* Checks every rule a session's callbacks must keep. */
static void check_session(const sess *s, int32_t run_result) {
  static const char *const end_keys[] = {"user-agent", "final-url",
                                         "window-size"};
  size_t i, j, finished_at = 0;
  int rank = 0, off_gui = 0, close_traced = 0;
  char value[600];

  check(s->finished == 1, "exactly one on_finished per session: got %d",
        s->finished);
  check(run_result == s->result, "run() returned %s but on_finished got %s",
        result_name(run_result), result_name(s->result));
  check(s->result != HTS_BL_RESULT_NONE, "a session ended with RESULT_NONE");
  check(s->id != 0 && !s->id_reused, "session id %llu is zero or was reused",
        (unsigned long long) s->id);
  check(!s->early, "a callback came before on_open");
  lock();
  for (i = 0; i < event_count; i++) {
    const event *e = &events[i];
    int r = 0;

    if (e->id != s->id)
      continue;
    if (!e->on_gui)
      off_gui++;
    if (e->kind == K_TRACE) {
      if (e->code == HTS_BL_EV_CLOSE && e->status == s->result)
        close_traced = 1;
      continue;
    }
    if (e->kind == K_FINISHED && finished_at == 0)
      finished_at = i;
    else if (finished_at != 0)
      check(0, "a callback ran after on_finished (kind %d)", e->kind);
    /* The end sequence ranks on_page 1, the end on_info keys 2, on_cookie 3
       and on_finished 4, and a rank never goes down. */
    if (e->kind == K_PAGE)
      r = 1;
    else if (e->kind == K_INFO)
      for (j = 0; j < sizeof(end_keys) / sizeof(end_keys[0]); j++)
        r = strcmp(e->text, end_keys[j]) == 0 ? 2 : r;
    else if (e->kind == K_COOKIE)
      r = 3;
    else if (e->kind == K_FINISHED)
      r = 4;
    if (r > 0 && r < rank)
      check(0,
            "end order: on_page, on_info, on_cookie, on_finished; got kind %d "
            "after rank %d",
            e->kind, rank);
    else if (r > 0)
      rank = r;
    if (e->kind == K_PAGE) {
      check(is_origin(e->text),
            "on_page reported %s, which is not a server origin", e->text);
      for (j = i + 1; j < event_count; j++)
        if (events[j].id == s->id && events[j].kind == K_PAGE &&
            strcmp(events[j].text, e->text) == 0) {
          check(0, "on_page reported %s twice", e->text);
          break;
        }
    }
  }
  unlock();
  check(off_gui == 0,
        "thread: %d callback(s) ran off the thread that called open()",
        off_gui);
  check(close_traced, "no trace CLOSE event with status %s",
        result_name(s->result));
  if (!s->opened)
    return;
  for (j = 0; j < sizeof(end_keys) / sizeof(end_keys[0]); j++)
    check(count_kind(s->id, K_INFO, end_keys[j]) == 1,
          "on_info: %s came %d times at the end of a %s session, want once",
          end_keys[j], count_kind(s->id, K_INFO, end_keys[j]),
          result_name(s->result));
  info_value(s->id, "window-size", value, sizeof(value));
  check(strcmp(value, "800x600") == 0,
        "on_info: window-size is \"%s\", configure() set 800x600", value);
  info_value(s->id, "user-agent", value, sizeof(value));
  check(strcmp(value, SUITE_UA) == 0,
        "on_info: user-agent is \"%s\", configure() set %s", value, SUITE_UA);
}

/* What session() runs. Unset fields are zero. */
typedef struct session_spec {
  int32_t mode;
  const char *profile;
  const char *url;
  int action;       /* ACT_*, done by the helper thread */
  const char *path; /* the page load that triggers the action */
  int32_t close_mode;
  int self_close_on_open;
  int cookie_budget, page_budget;
  int wait_close; /* check that the helper's close() did not block */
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
  s->on_open_hook = spec->on_open_hook;
  if (spec->wait_close)
    s->on_finished_hook = wait_close_returned;
  request_init(&req, s, spec->mode, spec->profile, spec->url);
  memset(&h, 0, sizeof(h));
  h.s = s;
  h.action = spec->action;
  h.path = spec->path;
  h.mode = spec->close_mode;
  s->helper = &h;
  spawned = thread_spawn(&t, helper_main, &h);
  check(spawned, "could not start the helper thread");
  r = api->run(&req);
  if (spawned)
    thread_join(t);
  s->helper = NULL;
  check(!h.timed_out,
        "the session did not end within %d s, so the suite closed it",
        DEADLINE_MS / 1000);
  if (spec->wait_close && h.acted)
    check(!s->close_blocked,
          "close() from another thread had not returned when on_finished ran: "
          "it must post and never block");
  if (hout != NULL)
    *hout = h;
  check_session(s, r);
  return r;
}

/* Predicates for the host loop. */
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

/* Pumps the host loop until a plain open() session ends, closing it first. */
static void finish_open_session(sess *s) {
  if (!sess_finished(s)) {
    api->close(s->id, HTS_BL_CLOSE_DISCARD);
    host_loop(host_ctx, sess_finished, s, DEADLINE_MS);
  }
}

/* The login cookies blserver.py sets, and what each must look like. */
#define SS_UNSET (-2) /* no SameSite attribute: UNKNOWN or the LAX default */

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

/* Checks the session's cookies against the server's last login on HOST. */
static void check_login_cookies(hts_browser_login_id id, const char *host) {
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
  for (i = 0; i < N_LOGIN_COOKIES; i++) {
    const cookie_want *w = &login_cookies[i];
    const cookie_rec *c = find_cookie(id, w->name);
    const char *want = jstr(values, w->name);
    char domain[300];
    int64_t exp_lo = w->persistent ? (int64_t) pe->num - 2 : -1;
    int64_t exp_hi = w->persistent ? (int64_t) pe->num + 2 : -1;
    int ss_ok;

    if (w->https_only && !https)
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
                                      c->same_site == HTS_BL_SAMESITE_LAX));
    check(ss_ok, "same_site: %s has %d, want %d", w->name, (int) c->same_site,
          w->same_site);
  }
out:
  jfree(state);
}

/* A site on_page must report: REDIRECT_ONLY sites only sent a 302. */
typedef struct page_want {
  const char *origin; /* a ready-file key */
  int redirect_only;
} page_want;

/* Checks the session's on_page sites: the expected ones, in this order. */
static void check_pages(hts_browser_login_id id, const page_want *want,
                        size_t n) {
  size_t i, k;
  int last = -1;

  lock();
  for (i = 0; i < event_count; i++) {
    int at = -1;

    if (events[i].id != id || events[i].kind != K_PAGE)
      continue;
    for (k = 0; k < n; k++)
      if (strcmp(events[i].text, ready_str(want[k].origin)) == 0)
        at = (int) k;
    if (at < 0)
      check(0, "on_page reported %s, a site this case never loads",
            events[i].text);
    else if (at < last)
      check(0, "on_page order: %s came after %s", events[i].text,
            ready_str(want[last].origin));
    else
      last = at;
  }
  unlock();
  for (k = 0; k < n; k++) {
    const char *site = ready_str(want[k].origin);

    if (want[k].redirect_only && !eng->reports_redirect_sites)
      continue;
    check(count_kind(id, K_PAGE, site) > 0,
          want[k].redirect_only
              ? "on_page did not report the redirect's site %s"
              : "on_page did not report %s",
          site);
  }
}

/* Every request the backend sent, as /log saw it, carries VALUE in header
   field KEY. */
static void check_log_header(const char *key, const char *value) {
  jnode *log = server_json("/log");
  size_t i;
  int seen = 0;

  for (i = 0; log != NULL && i < log->count; i++) {
    const char *path = jstr(log->items[i], "path");
    const char *got = jstr(log->items[i], key);

    if (path == NULL || is_control_path(path))
      continue;
    seen++;
    if (!check(got != NULL && strcmp(got, value) == 0,
               "%s: the request for %s sent \"%s\", configure() set %s", key,
               path, got != NULL ? got : "(none)", value))
      break;
  }
  check(seen > 0, "%s: the server logged no request from the backend", key);
  jfree(log);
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

static void case_bad_request(void) {
  hts_browser_login_request req;

  struct {
    hts_browser_login_request req;
    char tail[32];
  } big;

  static sess s;
  sess b;
  char ver[16];
  int32_t r = HTS_BL_RESULT_NONE;
  hts_browser_login_id id;
  size_t i;
  int tail_kept = 1;

  set_case("bad-request");
  configure(NULL, NULL, 0);
  memset(&s, 0, sizeof(s));
  request_init(&req, &s, HTS_BL_PROFILE_MEMORY, "bl-bad", NULL);
  req.size = HTS_BL_REQUEST_SIZE_1 - 1;
  id = api->open(&req, &r);
  if (id != 0)
    api->close(id, HTS_BL_CLOSE_DISCARD);
  check(id == 0 && r == HTS_BL_RESULT_BAD_REQUEST,
        "BAD_REQUEST: open() with a size below ABI 1 answered id %s, %s",
        id != 0 ? "non-zero" : "0", result_name(r));
  id = api->open(&req, NULL);
  if (id != 0)
    api->close(id, HTS_BL_CLOSE_DISCARD);
  check(id == 0,
        "BAD_REQUEST: open() with a NULL result pointer opened a session");
  req.size = sizeof(req);
  req.on_finished = NULL;
  r = HTS_BL_RESULT_NONE;
  id = api->open(&req, &r);
  if (id != 0)
    api->close(id, HTS_BL_CLOSE_DISCARD);
  check(id == 0 && r == HTS_BL_RESULT_BAD_REQUEST,
        "BAD_REQUEST: open() with no on_finished answered %s", result_name(r));
  req.on_finished = cb_finished;
  req.profile_mode = 7;
  s.self_close_on_open = 1;
  check(api->run(&req) == HTS_BL_RESULT_BAD_REQUEST,
        "BAD_REQUEST: run() with profile_mode 7 was accepted");
  check(s.finished == 0, "a refused open() or run() called on_finished");
  check(api->cookies("bl-bad", 7, cb_cookie, &s) == HTS_BL_RESULT_BAD_REQUEST,
        "BAD_REQUEST: cookies() with profile_mode 7 was accepted");
  check(api->cookies("bl-bad", HTS_BL_PROFILE_MEMORY, NULL, NULL) ==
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
  r = api->run(&big.req);
  check(r == HTS_BL_RESULT_DISCARDED,
        "a request %u bytes long, above the ABI 1 size, answered %s",
        (unsigned) sizeof(big), result_name(r));
  if (r != HTS_BL_RESULT_BAD_REQUEST)
    check_session(&b, r);
  api->forget("bl-big", HTS_BL_PROFILE_MEMORY, 2000);

  /* available() cuts the version to fit. */
  set_case("available");
  memset(ver, 'Z', sizeof(ver));
  check(api->available(ver, 4) == 1, "available() answered 0");
  for (i = 4; i < sizeof(ver); i++)
    tail_kept = tail_kept && ver[i] == 'Z';
  check(memchr(ver, '\0', 4) != NULL && tail_kept,
        "available() wrote past a 4-byte version buffer, or left it "
        "unterminated");
}

static void case_done(void) {
  sess s;
  char url[600], host[256], final_url[600];
  static const page_want pages[] = {{.origin = "https_bl"}};
  int32_t r;

  set_case("done");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  host_of(host, sizeof(host), "https_bl");
  configure(url, NULL, 0);
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-done",
                               .url = url},
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON, "Done: expected DONE_BUTTON, got %s",
        result_name(r));
  check_login_cookies(s.id, host);
  check_pages(s.id, pages, 1);
  info_value(s.id, "final-url", final_url, sizeof(final_url));
  check(strcmp(final_url, url) == 0, "on_info: final-url is \"%s\", want %s",
        final_url, url);
  check_log_header("user_agent", SUITE_UA);
  r = api->forget("bl-done", HTS_BL_PROFILE_MEMORY, 2000);
  check(forget_ok(r), "forget() of a MEMORY profile answered %s",
        result_name(r));
}

static void case_window(void) {
  sess s;
  char url[600], host[256];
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
  check_login_cookies(s.id, host);
  api->forget("bl-window", HTS_BL_PROFILE_MEMORY, 2000);
}

static void case_host_close(void) {
  sess s;
  helper h;
  char url[600], png[1100], host[256];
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
  /* An ended id: close() does nothing and screenshot() answers NO_SESSION. */
  api->close(s.id, HTS_BL_CLOSE_HARVEST);
  snprintf(png, sizeof(png), "%s/ended.png", scratch);
  r = tapi->screenshot(s.id, png);
  if (!unsupported("screenshot", r))
    check(r == HTS_BL_RESULT_NO_SESSION,
          "NO_SESSION: screenshot() of an ended session answered %s",
          result_name(r));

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
  api->forget("bl-host", HTS_BL_PROFILE_MEMORY, 2000);
}

static void case_browser_gone(void) {
  sess s;
  helper h;
  char url[600];
  static const page_want pages[] = {{.origin = "https_bl"}};
  int32_t r;

  set_case("browser-gone");
  if (!eng->kill_children) {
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
  th.crash_on = "/protected";
  th.crash_result = HTS_BL_RESULT_NONE;
  r = session(&s,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-crash",
                               .url = url,
                               .action = ACT_WAIT_CRASH,
                               .path = "/protected",
                               .close_mode = HTS_BL_CLOSE_HARVEST},
              NULL);
  th.crash_on = NULL;
  lock();
  cr = th.crash_result;
  unlock();
  if (!unsupported("crash_renderer", cr)) {
    check(cr == HTS_BL_RESULT_OK,
          "crash_renderer() inside a callback answered %s", result_name(cr));
    check(saw_trace(s.id, HTS_BL_EV_RENDERER_CRASH),
          "renderer crash: no RENDERER_CRASH trace");
    check(count_kind(s.id, K_INFO, "renderer-crash") == 1,
          "renderer crash: on_info renderer-crash came %d times, want once",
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
static sess re_a, re_b, re_x;
static int re_b_opened_inside_open;

static void re_b_finished(sess *s) {
  (void) s;
  api->close(re_a.id, HTS_BL_CLOSE_DISCARD);
}

static void re_a_open(sess *s) {
  hts_browser_login_request req;
  int32_t r;
  char ver[HTS_BL_VERSION_MAX], folder[16];
  hts_browser_login_id bid;

  r = api->cookies("bl-re", HTS_BL_PROFILE_MEMORY, cb_cookie, s);
  check(r == HTS_BL_RESULT_BUSY,
        "BUSY: cookies() inside a callback was not refused (%s)",
        result_name(r));
  r = api->forget("bl-re-other", HTS_BL_PROFILE_MEMORY, 0);
  check(r == HTS_BL_RESULT_BUSY,
        "BUSY: forget() inside a callback was not refused (%s)",
        result_name(r));
  memset(&re_x, 0, sizeof(re_x));
  re_x.self_close_on_open = 1;
  request_init(&req, &re_x, HTS_BL_PROFILE_MEMORY, "bl-re-x", NULL);
  r = api->run(&req);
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
  th.in_my_open = 1;
  bid = api->open(&req, &r);
  th.in_my_open = 0;
  re_b_opened_inside_open = re_b.opened;
  if (!check(bid != 0, "open() inside a callback answered %s", result_name(r)))
    api->close(s->id, HTS_BL_CLOSE_DISCARD);
}

static void case_reentrancy(void) {
  int32_t r;

  set_case("reentrancy");
  configure(NULL, NULL, 0);
  th.probe_open = 1;
  th.probed = 0;
  r = session(&re_a,
              &(session_spec) {.mode = HTS_BL_PROFILE_MEMORY,
                               .profile = "bl-re",
                               .on_open_hook = re_a_open},
              NULL);
  th.probe_open = 0;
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
  api->forget("bl-re", HTS_BL_PROFILE_MEMORY, 2000);
  api->forget("bl-re-b", HTS_BL_PROFILE_MEMORY, 2000);
  api->forget("bl-probe", HTS_BL_PROFILE_MEMORY, 2000);
}

/* forget() ends the profile's live sessions as DISCARDED before it returns,
   and open() of that profile meanwhile answers BUSY. */
static sess fl_s, fl_late;
static int32_t fl_late_result;
static hts_browser_login_id fl_late_id;

static void fl_finished(sess *s) {
  hts_browser_login_request req;

  (void) s;
  memset(&fl_late, 0, sizeof(fl_late));
  request_init(&req, &fl_late, HTS_BL_PROFILE_MEMORY, "bl-forget-live", NULL);
  fl_late_result = HTS_BL_RESULT_NONE;
  fl_late_id = api->open(&req, &fl_late_result);
  if (fl_late_id != 0)
    api->close(fl_late_id, HTS_BL_CLOSE_DISCARD);
}

static void case_forget_live(void) {
  hts_browser_login_request req;
  int32_t r = HTS_BL_RESULT_NONE;
  hts_browser_login_id id;
  int finished;
  int32_t result;

  set_case("forget-live");
  configure(NULL, NULL, 0);
  memset(&fl_s, 0, sizeof(fl_s));
  fl_s.on_finished_hook = fl_finished;
  request_init(&req, &fl_s, HTS_BL_PROFILE_MEMORY, "bl-forget-live", NULL);
  id = api->open(&req, &r);
  if (!check(id != 0, "open() answered %s", result_name(r)))
    return;
  check(host_loop(host_ctx, sess_opened, &fl_s, DEADLINE_MS),
        "on_open never came while the host loop pumped");
  r = api->forget("bl-forget-live", HTS_BL_PROFILE_MEMORY, 2000);
  lock();
  finished = fl_s.finished;
  result = fl_s.result;
  unlock();
  check(forget_ok(r), "forget() answered %s", result_name(r));
  check(finished == 1 && result == HTS_BL_RESULT_DISCARDED,
        "forget() returned before its live session ended as DISCARDED "
        "(finished %d, %s)",
        finished, result_name(result));
  check(fl_late_id == 0 && fl_late_result == HTS_BL_RESULT_BUSY,
        "open() of a profile during its forget() answered %s, want BUSY",
        fl_late_id != 0 ? "a session" : result_name(fl_late_result));
  finish_open_session(&fl_s);
  check_session(&fl_s, fl_s.result);
  if (fl_late_id != 0) {
    fl_late.id = fl_late_id;
    finish_open_session(&fl_late);
  }
  api->forget("bl-forget-live", HTS_BL_PROFILE_MEMORY, 2000);
}

/* Searches the files under DIR for any of NEEDLES. HIT names the first find. */
static int scan_dir(const char *dir, const char *const *needles, char *hit,
                    size_t hit_size) {
  static char buf[1 << 20];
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
    int sub = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    int regular = !sub;
#else
  while (!found && (e = readdir(d)) != NULL) {
    const char *name = e->d_name;
    struct stat st;
    int sub, regular;
#endif
    char path[1200];
    FILE *f;
    size_t keep = 0, n, i;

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
      found = scan_dir(path, needles, hit, hit_size);
      continue;
    }
    if (!regular || (f = fopen(path, "rb")) == NULL)
      continue;
    /* Each read keeps the tail of the last one, so no needle hides across
       the boundary. */
    while (!found && (n = fread(buf + keep, 1, sizeof(buf) - keep, f)) > 0) {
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
  url_of(done, sizeof(done), "https_bl", "/storage?set=1");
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

/* Did the server's last /storage request carry VALUE? */
static int storage_saw(const jnode *state, const char *value) {
  const char *h = jstr(jget(state, "cookie_header"), "/storage");

  return h != NULL && value[0] != '\0' && strstr(h, value) != NULL;
}

static const char *storage_status(const jnode *state) {
  const char *st = jstr(jget(state, "storage_seen"), "status");

  return st != NULL ? st : "(no report)";
}

/* What a cookies() call handed over: "name=value" per cookie, and a budget
   like a session's. */
typedef struct jar_list {
  char text[2048];
  int calls, budget;
} jar_list;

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

static int32_t jar_of(const char *profile, int32_t mode, jar_list *j) {
  memset(j, 0, sizeof(*j));
  return api->cookies(profile, mode, collect, j);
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

static void memory_scan(const leftovers *l, const char *when) {
  char hit[1400];

  if (!eng->disk_scan) {
    skip("MEMORY disk check %s: %s writes outside HOME and TMPDIR", when,
         eng->name);
    return;
  }
  check(!scan_dir(scratch, l->needles, hit, sizeof(hit)),
        "MEMORY: a login value is on disk %s: %s", when, hit);
}

static void case_memory(void) {
  jar_list j;
  char folder[1100];
  int32_t r;
  size_t i;

  set_case("memory");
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
  r = tapi->storage("bl-mem", HTS_BL_PROFILE_MEMORY, folder, sizeof(folder));
  if (!unsupported("storage", r))
    check(r == HTS_BL_RESULT_OK && folder[0] == '\0',
          "MEMORY: storage() answered %s \"%s\", want OK \"\"", result_name(r),
          r == HTS_BL_RESULT_OK ? folder : "");
  memory_scan(&mem_left, "after the session");
  r = jar_of("bl-mem", HTS_BL_PROFILE_MEMORY, &j);
  check(r == HTS_BL_RESULT_OK, "MEMORY: cookies() with no window answered %s",
        result_name(r));
  for (i = 0; i < mem_left.cookie_count; i++)
    check(jar_has(&j, mem_left.names[i], mem_left.values[i]),
          "MEMORY: cookies() with no window did not hand over %s=%s (got%s)",
          mem_left.names[i], mem_left.values[i], j.text);
  r = jar_of("bl-mem-other", HTS_BL_PROFILE_MEMORY, &j);
  check(r == HTS_BL_RESULT_OK && j.calls == 0,
        "MEMORY: another MEMORY name shares the login: cookies() answered %s "
        "with%s",
        result_name(r), j.text);
  memset(&j, 0, sizeof(j));
  j.budget = 1;
  r = api->cookies("bl-mem", HTS_BL_PROFILE_MEMORY, collect, &j);
  check(r == HTS_BL_RESULT_OK && j.calls == 1,
        "cookies(): on_cookie answered 0 and still got %d call(s)", j.calls);
  r = api->forget("bl-mem", HTS_BL_PROFILE_MEMORY, 2000);
  check(forget_ok(r), "MEMORY: forget() answered %s", result_name(r));
  r = jar_of("bl-mem", HTS_BL_PROFILE_MEMORY, &j);
  check(!jar_has(&j, "sid", NULL), "MEMORY: forget() left the sid");
  memory_scan(&mem_left, "after forget()");
}

static void case_keep(void) {
  leftovers l;
  jar_list j;
  char keep[1100], folder[1100];
  const char *control[2] = {NULL, NULL};
  const char *persist;
  jnode *st;
  int32_t r;

  set_case("keep");
  snprintf(keep, sizeof(keep), "%s/home/blprofiles/keep", scratch);
  login_with_storage(HTS_BL_PROFILE_KEEP, keep);
  read_leftovers(&l);
  persist = leftover(&l, "persist");
  /* The positive control: the scan finds what a KEEP profile writes. */
  control[0] = eng->disk_cookie != NULL ? leftover(&l, eng->disk_cookie)
               : l.has_marker           ? l.values[l.cookie_count]
                                        : NULL;
  if (!eng->disk_scan)
    skip("KEEP disk control: %s writes outside HOME and TMPDIR", eng->name);
  else if (check(control[0] != NULL && control[0][0] != '\0',
                 "KEEP control: the server issued no %s",
                 eng->disk_cookie != NULL ? eng->disk_cookie : "marker"))
    check(host_loop(host_ctx, disk_has, (void *) control, eng->flush_ms),
          "KEEP control: the %s value is not on disk after %u ms, so the "
          "MEMORY disk check proves nothing",
          eng->disk_cookie != NULL ? eng->disk_cookie : "storage marker",
          (unsigned) eng->flush_ms);
  r = tapi->storage(keep, HTS_BL_PROFILE_KEEP, folder, sizeof(folder));
  if (!unsupported("storage", r))
    check(
        r == HTS_BL_RESULT_OK && is_dir(folder) && path_inside(folder, scratch),
        "KEEP: storage() answered %s \"%s\", want a folder in the scratch tree",
        result_name(r), r == HTS_BL_RESULT_OK ? folder : "");
  r = jar_of(keep, HTS_BL_PROFILE_KEEP, &j);
  check(r == HTS_BL_RESULT_OK && jar_has(&j, "persist", persist),
        "KEEP: cookies() answered %s without persist=%s (got%s)",
        result_name(r), persist, j.text);
  st = reload_storage(HTS_BL_PROFILE_KEEP, keep);
  check(storage_saw(st, persist),
        "KEEP: the next session did not send the kept persist cookie");
  check(strcmp(storage_status(st), "PRESENT") == 0,
        "KEEP: localStorage marker status %s, want PRESENT",
        storage_status(st));
  jfree(st);

  set_case("too-small");
  memset(folder, 'X', sizeof(folder));
  r = tapi->storage(keep, HTS_BL_PROFILE_KEEP, folder, 4);
  if (!unsupported("storage", r))
    check(r == HTS_BL_RESULT_TOO_SMALL && folder[0] == 'X' && folder[3] == 'X',
          "TOO_SMALL: storage() into 4 bytes answered %s and %s the buffer",
          result_name(r), folder[0] == 'X' ? "kept" : "wrote");

  set_case("keep");
  r = tapi->storage(keep, HTS_BL_PROFILE_KEEP, folder, sizeof(folder));
  if (r != HTS_BL_RESULT_OK)
    copy(folder, sizeof(folder), keep);
  r = api->forget(keep, HTS_BL_PROFILE_KEEP, 2000);
  check(forget_ok(r), "KEEP: forget() answered %s", result_name(r));
  if (r == HTS_BL_RESULT_OK)
    check(!is_dir(folder), "KEEP: forget() answered OK and left %s", folder);
  r = jar_of(keep, HTS_BL_PROFILE_KEEP, &j);
  check(!jar_has(&j, "persist", NULL),
        "KEEP: forget() left the login: cookies() still has%s", j.text);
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
  api->forget(fresh, HTS_BL_PROFILE_FRESH, 2000);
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
  log = server_json("/log");
  for (i = 0; log != NULL && i < log->count; i++) {
    const jnode *e = log->items[i];
    const char *h = jstr(e, "host");
    const jnode *ck = jget(e, "cookies");

    if (h != NULL && strncmp(h, other, strlen(other)) == 0)
      check(ck != NULL && ck->count == 0,
            "a cookie of localhost reached the other origin %s", h);
  }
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
  api->forget("bl-budget", HTS_BL_PROFILE_MEMORY, 2000);
}

static void case_logout(void) {
  sess s;
  jar_list j;
  char url[600], sid1[128] = "";
  const cookie_rec *c;
  jnode *st;
  const jnode *issued, *logins;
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
  logins = jget(st, "logins");
  issued = jget(last_issued(st), "cookies");
  c = find_cookie(s.id, "sid");
  check(logins != NULL && logins->type == J_NUM && logins->num == 2,
        "the session after /expire did not log in again");
  check(c != NULL && jstr(issued, "sid") != NULL &&
            strcmp(c->value, jstr(issued, "sid")) == 0 &&
            strcmp(c->value, sid1) != 0,
        "after a new login the harvest has sid %s, the server set %s",
        c != NULL ? c->value : "(none)",
        jstr(issued, "sid") != NULL ? jstr(issued, "sid") : "(none)");
  jfree(st);
  api->forget("bl-exp", HTS_BL_PROFILE_MEMORY, 2000);
}

static void case_absent_forced(void) {
  hts_browser_login_request req;
  sess s;
  int32_t r = HTS_BL_RESULT_NONE;
  hts_browser_login_id id;

  set_case("force-absent");
  if (configure(NULL, NULL, 1) != HTS_BL_RESULT_OK)
    return;
  check(api->available(NULL, 0) == 0,
        "NO_RUNTIME: available() answered 1 under force_absent");
  memset(&s, 0, sizeof(s));
  request_init(&req, &s, HTS_BL_PROFILE_MEMORY, "bl-absent", NULL);
  id = api->open(&req, &r);
  if (id != 0)
    api->close(id, HTS_BL_CLOSE_DISCARD);
  check(id == 0 && r == HTS_BL_RESULT_NO_RUNTIME,
        "NO_RUNTIME: open() under force_absent answered %s", result_name(r));
  r = api->cookies("bl-absent", HTS_BL_PROFILE_MEMORY, cb_cookie, &s);
  check(r == HTS_BL_RESULT_NO_RUNTIME,
        "NO_RUNTIME: cookies() under force_absent answered %s", result_name(r));
  check(s.finished == 0, "a refused open() called on_finished");
  if (id != 0) {
    s.id = id;
    finish_open_session(&s);
  }
  configure(NULL, NULL, 0);
  check(api->available(NULL, 0) == 1,
        "available() still answers 0 once force_absent is cleared");
}

static void case_absent_env(void) {
  hts_browser_login_request req;
  sess s;
  int32_t r = HTS_BL_RESULT_NONE;
  int avail;
  hts_browser_login_id id;

  set_case("runtime-absent");
  avail = api->available(NULL, 0);
  memset(&s, 0, sizeof(s));
  request_init(&req, &s, HTS_BL_PROFILE_MEMORY, "bl-absent", NULL);
  id = api->open(&req, &r);
  if (id != 0) {
    s.id = id;
    finish_open_session(&s);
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
  check_log_header("accept_language", "fr-FR");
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
  id = api->open(&req, &r);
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
  host_loop(host_ctx, sess_finished, &s, DEADLINE_MS);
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
  api = api_table;
  tapi = test_table;
  host_loop = loop;
  host_ctx = loop_ctx;
  opt = options;
  copy(scratch, sizeof(scratch), options->scratch);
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
    case_setup();
    case_bad_request();
    case_done();
    case_window();
    case_host_close();
    case_browser_gone();
    case_crash();
    case_reentrancy();
    case_forget_live();
    case_memory();
    case_keep();
    case_fresh();
    case_redirects();
    case_logout();
    case_absent_forced();
    case_accept_language();
    case_screenshot();
    untriggerable();
    if (mem_left.needles[0] != NULL) {
      set_case("memory");
      memory_scan(&mem_left, "at the end of the run");
    }
  }
  tapi->configure(NULL);
  set_case("log");
  check(events_dropped == 0 && cookies_dropped == 0 && used_count < MAX_IDS,
        "the suite's logs overflowed: %d event(s) and %d cookie(s) dropped, "
        "%u ids",
        events_dropped, cookies_dropped, (unsigned) used_count);
  set_case("summary");
  if (opt->report != NULL) {
    char text[64];

    snprintf(text, sizeof(text), "%d failure(s)", failures);
    opt->report(opt->report_ctx, failures ? "FAIL" : "PASS", "summary", text,
                0);
  } else {
    printf("%s summary: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    fflush(stdout);
  }
  jfree(ready);
  free(automation);
  return failures;
}
