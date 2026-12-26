/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Conformance suite for the browser login API. It drives one backend, loaded
   through its entry points, against the shared test server (blserver.py), and
   prints one PASS, FAIL or SKIP line per check. Without --backend it runs the
   built-in fake (blfake.c). Exit status: 0 when nothing failed, 1 otherwise,
   2 on a usage or setup error. */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include <tlhelp32.h>
#else
#include <dirent.h>
#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>
#ifdef __APPLE__
#include <libproc.h>
#endif
#endif

#include "htssafe.h"
#include "blhttp.h"
#include "blfake.h"

/* Threads and sleeps, so a Windows backend can run the suite too. */
#ifdef _WIN32
typedef DWORD bl_tid;
typedef HANDLE bl_thread;

static bl_tid self_tid(void) { return GetCurrentThreadId(); }

static int same_tid(bl_tid a, bl_tid b) { return a == b; }

static void sleep_ms(unsigned ms) { Sleep(ms); }

static CRITICAL_SECTION lock_cs;

static void lock_init(void) { InitializeCriticalSection(&lock_cs); }

static void lock(void) { EnterCriticalSection(&lock_cs); }

static void unlock(void) { LeaveCriticalSection(&lock_cs); }

typedef struct {
  void (*fn)(void *);
  void *arg;
} thread_start;

static DWORD WINAPI thread_main(LPVOID p) {
  thread_start *t = p;

  t->fn(t->arg);
  freet(t);
  return 0;
}

static int thread_spawn(bl_thread *t, void (*fn)(void *), void *arg) {
  thread_start *s = malloct(sizeof(*s));

  if (s == NULL)
    return 0;
  s->fn = fn;
  s->arg = arg;
  *t = CreateThread(NULL, 0, thread_main, s, 0, NULL);
  return *t != NULL;
}

static void thread_join(bl_thread t) {
  WaitForSingleObject(t, INFINITE);
  CloseHandle(t);
}
#else
typedef pthread_t bl_tid;
typedef pthread_t bl_thread;

static bl_tid self_tid(void) { return pthread_self(); }

static int same_tid(bl_tid a, bl_tid b) { return pthread_equal(a, b); }

static void sleep_ms(unsigned ms) { usleep(ms * 1000); }

static pthread_mutex_t lock_mx = PTHREAD_MUTEX_INITIALIZER;

static void lock_init(void) {}

static void lock(void) { pthread_mutex_lock(&lock_mx); }

static void unlock(void) { pthread_mutex_unlock(&lock_mx); }

typedef struct {
  void (*fn)(void *);
  void *arg;
} thread_start;

static void *thread_main(void *p) {
  thread_start s = *(thread_start *) p;

  freet(p);
  s.fn(s.arg);
  return NULL;
}

static int thread_spawn(bl_thread *t, void (*fn)(void *), void *arg) {
  thread_start *s = malloct(sizeof(*s));

  if (s == NULL)
    return 0;
  s->fn = fn;
  s->arg = arg;
  if (pthread_create(t, NULL, thread_main, s) != 0) {
    freet(s);
    return 0;
  }
  return 1;
}

static void thread_join(bl_thread t) { pthread_join(t, NULL); }
#endif

/* The engines and what each may skip. Nothing outside a row may answer
   UNSUPPORTED. */
typedef struct engine {
  const char *name;
  const char *const *unsupported; /* test calls allowed to answer UNSUPPORTED */
  int samesite_unknown;           /* same_site may be -1: Qt has no SameSite */
  int redirect_sites;    /* 0: on_page may miss a site seen only in a 302 */
  int absent_leg;        /* has a runtime folder variable */
  int absent_no_browser; /* NO_BROWSER also means runtime absent */
} engine;

static const char *const none[] = {NULL};
static const char *const wk_skips[] = {"crash_renderer", "accept_language",
                                       NULL};
static const engine engines[] = {
    {"fake", none, 0, 1, 1, 0},
    {"webview2", none, 0, 1, 1, 0},
    {"qt", none, 1, 0, 1, 1},
    {"wkwebview", wk_skips, 0, 1, 0, 0},
};

enum { K_OPEN, K_HELP, K_CLEAR, K_PAGE, K_INFO, K_COOKIE, K_FINISHED, K_TRACE };

typedef struct event {
  int kind;
  hts_browser_login_id id;
  int on_gui;
  int32_t code; /* result, trace event */
  int32_t status;
  char text[600];
  char text2[600];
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
static event events[MAX_EVENTS];
static size_t event_count;
static cookie_rec cookies[MAX_COOKIES];
static size_t cookie_count;

static const engine *eng;
static const hts_browser_login_api *api;
static const hts_browser_login_test_api *tapi;
static bl_tid gui;
static int failures;
static char scratch[1024];
static bl_json *ready;
static char *automation;
static char cur_case[64];

/* What the suite's own trace handler does, per case. */
static struct {
  int in_my_open; /* the suite is inside its own open() */
  int probe_open; /* try open() from an on_trace inside open() */
  int probed, probe_result;
  const char *crash_on; /* crash_renderer() at NAV_DONE 200 of this path */
  int crash_result;
} th;

static hts_browser_login_test_config config;

static void report(const char *verdict, const char *fmt, va_list ap) {
  printf("%s %s: ", verdict, cur_case);
  vprintf(fmt, ap);
  printf("\n");
  fflush(stdout);
}

static void fail(const char *fmt, ...) {
  va_list ap;

  va_start(ap, fmt);
  report("FAIL", fmt, ap);
  va_end(ap);
  failures++;
}

static void skip(const char *fmt, ...) {
  va_list ap;

  va_start(ap, fmt);
  report("SKIP", fmt, ap);
  va_end(ap);
}

static void note(const char *fmt, ...) {
  va_list ap;

  va_start(ap, fmt);
  report("NOTE", fmt, ap);
  va_end(ap);
}

static int check(int ok, const char *fmt, ...) {
  va_list ap;

  if (ok)
    return 1;
  va_start(ap, fmt);
  report("FAIL", fmt, ap);
  va_end(ap);
  failures++;
  return 0;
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

/* Returns 1 when RESULT is UNSUPPORTED: a SKIP inside the engine's row, a
   FAIL outside it. */
static int unsupported(const char *call, int32_t result) {
  const char *const *p;

  if (result != HTS_BL_RESULT_UNSUPPORTED)
    return 0;
  for (p = eng->unsupported; *p != NULL; p++)
    if (strcmp(*p, call) == 0) {
      skip("%s answered UNSUPPORTED, allowed for %s", call, eng->name);
      return 1;
    }
  fail("%s answered UNSUPPORTED outside the %s row of allowed skips", call,
       eng->name);
  return 1;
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
    snprintf(e->text, sizeof(e->text), "%s", text != NULL ? text : "");
    snprintf(e->text2, sizeof(e->text2), "%s", text2 != NULL ? text2 : "");
  }
  unlock();
}

/* One session as the suite sees it. */
typedef struct sess {
  hts_browser_login_id id;
  int32_t result;
  int finished, opened;
  int self_close_on_open; /* close(DISCARD) from on_open */
  int closed_in_callback_ended_early;
  void (*on_open_hook)(struct sess *);
  void (*on_finished_hook)(struct sess *);
  struct sess *peer;
} sess;

static void HTS_BL_CALL cb_open(void *ctx, hts_browser_login_id id) {
  sess *s = ctx;

  record(K_OPEN, id, 0, 0, NULL, NULL);
  s->id = id;
  s->opened = 1;
  if (s->on_open_hook != NULL)
    s->on_open_hook(s);
  if (s->self_close_on_open) {
    api->close(id, HTS_BL_CLOSE_DISCARD);
    if (s->finished)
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

  record(K_INFO, s->id, 0, 0, key, value);
}

static int32_t HTS_BL_CALL cb_page(void *ctx, const char *site) {
  sess *s = ctx;

  record(K_PAGE, s->id, 0, 0, site, NULL);
  return 1;
}

static int32_t HTS_BL_CALL cb_cookie(void *ctx,
                                     const hts_browser_login_cookie *c) {
  sess *s = ctx;

  record(K_COOKIE, s->id, 0, 0, c->name, c->value);
  lock();
  if (cookie_count < MAX_COOKIES) {
    cookie_rec *r = &cookies[cookie_count++];

    memset(r, 0, sizeof(*r));
    r->id = s->id;
    r->size = c->size;
    snprintf(r->name, sizeof(r->name), "%s", c->name != NULL ? c->name : "");
    snprintf(r->value, sizeof(r->value), "%s",
             c->value != NULL ? c->value : "");
    snprintf(r->domain, sizeof(r->domain), "%s",
             c->domain != NULL ? c->domain : "");
    snprintf(r->path, sizeof(r->path), "%s", c->path != NULL ? c->path : "");
    r->secure = c->secure;
    r->http_only = c->http_only;
    r->host_only = c->host_only;
    r->same_site = c->same_site;
    r->expires = c->expires;
  }
  unlock();
  return 1;
}

static void HTS_BL_CALL cb_finished(void *ctx, hts_browser_login_id id,
                                    int32_t result) {
  sess *s = ctx;

  record(K_FINISHED, id, result, 0, NULL, NULL);
  s->result = result;
  s->finished++;
  if (s->on_finished_hook != NULL)
    s->on_finished_hook(s);
}

static void HTS_BL_CALL cb_trace(void *ctx, hts_browser_login_id id, int32_t ev,
                                 const char *url, int32_t status,
                                 const char *detail) {
  (void) ctx;
  record(K_TRACE, id, ev, status, url, detail);
  if (th.probe_open && th.in_my_open && !th.probed) {
    hts_browser_login_request req;
    static sess dummy;
    int32_t r = HTS_BL_RESULT_NONE;
    hts_browser_login_id nid;

    th.probed = 1;
    memset(&req, 0, sizeof(req));
    memset(&dummy, 0, sizeof(dummy));
    req.size = sizeof(req);
    req.profile_mode = HTS_BL_PROFILE_MEMORY;
    req.profile = "bl-probe";
    req.ctx = &dummy;
    req.on_finished = cb_finished;
    nid = api->open(&req, &r);
    th.probe_result = nid == 0 ? r : -1;
    if (nid != 0)
      api->close(nid, HTS_BL_CLOSE_DISCARD);
  }
  if (th.crash_on != NULL && ev == HTS_BL_EV_NAV_DONE && status == 200 &&
      url != NULL && url_path_is(url, th.crash_on)) {
    th.crash_on = NULL;
    th.crash_result = tapi->crash_renderer(id);
  }
}

static void request_init(hts_browser_login_request *req, sess *s, int32_t mode,
                         const char *profile, const char *url) {
  memset(req, 0, sizeof(*req));
  memset(s, 0, sizeof(*s));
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

static int32_t configure(const char *done, const char *lang, int absent) {
  int32_t r;

  memset(&config, 0, sizeof(config));
  config.size = sizeof(config);
  config.on_trace = cb_trace;
  config.force_absent = absent;
  config.automation_script = automation;
  config.done_url_prefix = done;
  config.accept_language = lang;
  config.width = 800;
  config.height = 600;
  r = tapi->configure(&config);
  if (r != HTS_BL_RESULT_OK && !unsupported("configure", r))
    fail("configure() answered %s", result_name(r));
  return r;
}

/* Server access, over plain http to the loopback. */
static const char *ready_str(const char *key) {
  const char *v = bl_json_str(ready, key);

  return v != NULL ? v : "";
}

static bl_json *server_json(const char *path) {
  char url[512];
  char *body;
  bl_json *j;

  snprintf(url, sizeof(url), "%s%s", ready_str("http"), path);
  body = bl_http_get_body(url);
  j = bl_json_parse(body);
  freet(body);
  return j;
}

static void server_reset(void) { bl_json_free(server_json("/reset")); }

/* The last login the server issued: its cookie values, or NULL. */
static const bl_json *last_issued(const bl_json *state) {
  const bl_json *issued = bl_json_get(state, "issued");

  if (issued == NULL || issued->type != BL_J_ARR || issued->count == 0)
    return NULL;
  return issued->items[issued->count - 1];
}

/* Helpers acting from another thread, keyed on the trace. */
enum { ACT_NONE, ACT_CLOSE, ACT_KILL, ACT_WAIT_CRASH, ACT_WAIT_STORAGE };

typedef struct helper {
  sess *s;
  int action;
  const char *path; /* NAV_DONE 200 under this path triggers the action */
  int32_t mode;
  bl_tid tid;
  int acted;
} helper;

static int saw_nav_done(hts_browser_login_id id, const char *path) {
  size_t i;
  int found = 0;

  lock();
  for (i = 0; i < event_count && !found; i++)
    found = events[i].kind == K_TRACE && events[i].code == HTS_BL_EV_NAV_DONE &&
            events[i].status == 200 && (id == 0 || events[i].id == id) &&
            url_path_is(events[i].text, path);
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
    CloseHandle(snap);
  }
#elif defined(__APPLE__)
  pid_t kids[256];
  int n = proc_listchildpids(getpid(), kids, sizeof(kids)), i;

  for (i = 0; i < n; i++)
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
#endif
  return killed;
}

static void helper_main(void *arg) {
  helper *h = arg;
  int i;

  h->tid = self_tid();
  for (i = 0; i < 2000 && !h->s->finished; i++) {
    if (h->s->id != 0 && saw_nav_done(h->s->id, h->path)) {
      if (h->action == ACT_WAIT_CRASH) {
        if (th.crash_result == HTS_BL_RESULT_OK &&
            !saw_trace(h->s->id, HTS_BL_EV_RENDERER_CRASH)) {
          sleep_ms(10);
          continue;
        }
        sleep_ms(100);
      }
      if (h->action == ACT_WAIT_STORAGE) {
        bl_json *st = server_json("/state");
        const bl_json *seen = bl_json_get(st, "storage_seen");
        int done = seen != NULL && seen->type == BL_J_OBJ;

        bl_json_free(st);
        if (!done) {
          sleep_ms(20);
          continue;
        }
      }
      if (h->action == ACT_KILL) {
        if (kill_children() == 0)
          note("no child process to kill");
      } else {
        api->close(h->s->id, h->mode);
      }
      h->acted = 1;
      return;
    }
    sleep_ms(10);
  }
  /* Never hang the suite: give up and discard. */
  if (h->s->id != 0 && !h->s->finished)
    api->close(h->s->id, HTS_BL_CLOSE_DISCARD);
}

/* Checks every rule a session's callbacks must keep. */
static void check_session(const sess *s, int32_t run_result) {
  size_t i, first = 0, finished_at = 0;
  int seen_first = 0, rank = 0, off_gui = 0, close_traced = 0;

  check(s->finished == 1, "exactly one on_finished per session: got %d",
        s->finished);
  check(run_result == s->result, "run() returned %s but on_finished got %s",
        result_name(run_result), result_name(s->result));
  check(s->result != HTS_BL_RESULT_NONE, "a session ended with RESULT_NONE");
  lock();
  for (i = 0; i < event_count; i++) {
    const event *e = &events[i];
    int r = -1;

    if (e->id != s->id)
      continue;
    if (!e->on_gui)
      off_gui++;
    if (e->kind == K_TRACE) {
      if (e->code == HTS_BL_EV_CLOSE && e->status == s->result)
        close_traced = 1;
      continue;
    }
    if (!seen_first) {
      seen_first = 1;
      first = i;
    }
    if (e->kind == K_FINISHED && finished_at == 0)
      finished_at = i;
    else if (finished_at != 0)
      check(0, "a callback ran after on_finished (kind %d)", e->kind);
    if (e->kind == K_PAGE)
      r = 1;
    else if (e->kind == K_INFO && (strcmp(e->text, "user-agent") == 0 ||
                                   strcmp(e->text, "final-url") == 0 ||
                                   strcmp(e->text, "window-size") == 0))
      r = 2;
    else if (e->kind == K_COOKIE)
      r = 3;
    else if (e->kind == K_FINISHED)
      r = 4;
    if (r >= 0) {
      if (r < rank)
        check(0,
              "end order: on_page, on_info, on_cookie, on_finished; got "
              "kind %d after kind %d",
              e->kind, rank);
      else
        rank = r;
    }
  }
  if (seen_first)
    check(events[first].kind == K_OPEN,
          "on_open is not the session's first callback");
  unlock();
  check(off_gui == 0,
        "thread: %d callback(s) ran off the thread that called open()",
        off_gui);
  check(close_traced, "no trace CLOSE event with status %s",
        result_name(s->result));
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

static const cookie_rec *find_cookie(hts_browser_login_id id,
                                     const char *name) {
  size_t i;

  for (i = 0; i < cookie_count; i++)
    if ((id == 0 || cookies[i].id == id) && strcmp(cookies[i].name, name) == 0)
      return &cookies[i];
  return NULL;
}

/* Runs one session with run(), and a helper thread when ACTION asks. */
static int32_t session(sess *s, int32_t mode, const char *profile,
                       const char *url, int action, const char *path,
                       int32_t close_mode, helper *hout) {
  hts_browser_login_request req;
  helper h;
  bl_thread t;
  int spawned = 0;
  int32_t r;
  sess keep = *s;

  request_init(&req, s, mode, profile, url);
  s->on_open_hook = keep.on_open_hook;
  s->on_finished_hook = keep.on_finished_hook;
  s->self_close_on_open = keep.self_close_on_open;
  s->peer = keep.peer;
  memset(&h, 0, sizeof(h));
  h.s = s;
  h.action = action;
  h.path = path;
  h.mode = close_mode;
  if (action != ACT_NONE)
    spawned = thread_spawn(&t, helper_main, &h);
  r = api->run(&req);
  if (spawned)
    thread_join(t);
  if (hout != NULL)
    *hout = h;
  check_session(s, r);
  return r;
}

static void url_of(char *out, size_t size, const char *base, const char *path) {
  snprintf(out, size, "%s%s", ready_str(base), path);
}

/* --- cases --- */

static void case_abi(hts_browser_login_get_fn get,
                     hts_browser_login_get_test_fn get_test) {
  strcpy(cur_case, "abi");
  check(api->abi == HTS_BROWSER_LOGIN_ABI, "api->abi is %u", api->abi);
  check(api->size >= HTS_BL_API_SIZE_1, "api->size %u below ABI 1 size",
        api->size);
  check(api->available && api->open && api->run && api->close && api->cookies &&
            api->forget,
        "an ABI 1 member of the api table is NULL");
  check(get(HTS_BROWSER_LOGIN_ABI + 1) == NULL,
        "the entry point served an unknown ABI");
  check(tapi->abi == HTS_BROWSER_LOGIN_ABI, "test api abi is %u", tapi->abi);
  check(tapi->size >= HTS_BL_TEST_API_SIZE_1,
        "test api size %u below ABI 1 size", tapi->size);
  check(tapi->configure && tapi->crash_renderer && tapi->storage &&
            tapi->screenshot,
        "an ABI 1 member of the test table is NULL");
  check(get_test(HTS_BROWSER_LOGIN_ABI + 1) == NULL,
        "the test entry point served an unknown ABI");
}

static void case_bad_request(void) {
  hts_browser_login_request req;
  static sess s;
  int32_t r = HTS_BL_RESULT_NONE;
  hts_browser_login_id id;

  strcpy(cur_case, "bad-request");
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
  check(id == 0 && r == HTS_BL_RESULT_BAD_REQUEST,
        "BAD_REQUEST: open() with no on_finished answered %s", result_name(r));
  req.on_finished = cb_finished;
  req.profile_mode = 7;
  check(api->run(&req) == HTS_BL_RESULT_BAD_REQUEST,
        "BAD_REQUEST: run() with profile_mode 7 was accepted");
  if (id != 0)
    api->close(id, HTS_BL_CLOSE_DISCARD);
}

static void check_login_cookies(hts_browser_login_id id) {
  bl_json *state = server_json("/state");
  const bl_json *issued = last_issued(state), *values, *pe;
  static const char *const names[] = {"sid",       "persist",   "domcookie",
                                      "strict",    "jsvisible", "nonesecure",
                                      "secureonly"};
  size_t i;

  values = bl_json_get(issued, "cookies");
  pe = bl_json_get(issued, "persist_expires");
  if (!check(values != NULL && pe != NULL && pe->type == BL_J_NUM,
             "the server issued no login"))
    goto out;
  for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
    const cookie_rec *c = find_cookie(id, names[i]);
    const char *want = bl_json_str(values, names[i]);

    if (!check(c != NULL, "cookie %s was not reported", names[i]))
      continue;
    check(want != NULL && strcmp(c->value, want) == 0,
          "cookie %s: value %s, the server set %s", names[i], c->value,
          want != NULL ? want : "(none)");
    check(c->size >= HTS_BL_COOKIE_SIZE_1, "cookie %s: size %u", names[i],
          c->size);
    check(strcmp(c->path, "/") == 0, "cookie %s: path %s", names[i], c->path);
  }
#define CK(name, cond, ...)                                                    \
  do {                                                                         \
    const cookie_rec *c = find_cookie(id, name);                               \
    if (c != NULL)                                                             \
      check(cond, __VA_ARGS__);                                                \
  } while (0)
  CK("sid", c->host_only == 1 && strcmp(c->domain, "app.bl.localhost") == 0,
     "host_only: sid has host_only %d domain %s, want 1 app.bl.localhost",
     c->host_only, c->domain);
  CK("domcookie", c->host_only == 0 && strcmp(c->domain, ".bl.localhost") == 0,
     "host_only: domcookie has host_only %d domain %s, want 0 .bl.localhost",
     c->host_only, c->domain);
  CK("sid", c->http_only == 1 && c->secure == 0,
     "flags: sid http_only %d secure %d", c->http_only, c->secure);
  CK("jsvisible", c->http_only == 0, "flags: jsvisible is http_only");
  CK("nonesecure", c->secure == 1, "flags: nonesecure is not secure");
  CK("secureonly", c->secure == 1, "flags: secureonly is not secure");
  CK("sid", c->expires == -1, "expires: session cookie sid has %lld",
     (long long) c->expires);
  CK("persist",
     c->expires >= (int64_t) pe->num - 2 && c->expires <= (int64_t) pe->num + 2,
     "expires: persist has %lld, the server set %lld", (long long) c->expires,
     (long long) pe->num);
  if (eng->samesite_unknown) {
    note("same_site not checked: %s has no SameSite", eng->name);
  } else {
    CK("sid", c->same_site == HTS_BL_SAMESITE_LAX,
       "same_site: sid has %d, want LAX", c->same_site);
    CK("strict", c->same_site == HTS_BL_SAMESITE_STRICT,
       "same_site: strict has %d, want STRICT", c->same_site);
    CK("nonesecure", c->same_site == HTS_BL_SAMESITE_NONE,
       "same_site: nonesecure has %d, want NONE", c->same_site);
  }
#undef CK
out:
  bl_json_free(state);
}

static int has_page(hts_browser_login_id id, const char *site) {
  return count_kind(id, K_PAGE, site) > 0;
}

static void case_done(void) {
  sess s;
  char url[600], done[600], prof[64];
  int32_t r;

  strcpy(cur_case, "done");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  snprintf(done, sizeof(done), "%s", url);
  snprintf(prof, sizeof(prof), "bl-done-%d", (int) time(NULL));
  configure(done, NULL, 0);
  memset(&s, 0, sizeof(s));
  r = session(&s, HTS_BL_PROFILE_MEMORY, prof, url, ACT_NONE, NULL, 0, NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON, "Done: expected DONE_BUTTON, got %s",
        result_name(r));
  check_login_cookies(s.id);
  check(has_page(s.id, ready_str("https_bl")), "on_page did not report %s",
        ready_str("https_bl"));
  check(count_kind(s.id, K_INFO, "user-agent") == 1 &&
            count_kind(s.id, K_INFO, "final-url") == 1 &&
            count_kind(s.id, K_INFO, "window-size") == 1,
        "on_info: user-agent, final-url and window-size once each");
  check(saw_nav_done(s.id, "/protected"), "trace: no NAV_DONE 200 for %s", url);
  check(api->forget(prof, HTS_BL_PROFILE_MEMORY, 2000) == HTS_BL_RESULT_OK,
        "forget() of a MEMORY profile failed");
}

static void case_window(void) {
  sess s;
  char url[600];
  int32_t r;

  strcpy(cur_case, "window");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/login?next=/close-window");
  configure(NULL, NULL, 0);
  memset(&s, 0, sizeof(s));
  r = session(&s, HTS_BL_PROFILE_MEMORY, "bl-window", url, ACT_NONE, NULL, 0,
              NULL);
  check(r == HTS_BL_RESULT_DONE_WINDOW, "WINDOW: expected DONE_WINDOW, got %s",
        result_name(r));
  check(find_cookie(s.id, "sid") != NULL,
        "WINDOW: the close button harvests, and no sid came");
  api->forget("bl-window", HTS_BL_PROFILE_MEMORY, 2000);
}

static void case_host_close(void) {
  sess s;
  helper h;
  char url[600], png[1100];
  int32_t r;

  strcpy(cur_case, "host-close");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  configure(NULL, NULL, 0);
  memset(&s, 0, sizeof(s));
  r = session(&s, HTS_BL_PROFILE_MEMORY, "bl-host", url, ACT_CLOSE,
              "/protected", HTS_BL_CLOSE_HARVEST, &h);
  check(h.acted, "the helper thread never saw /protected load");
  check(!same_tid(h.tid, gui), "close() was not called from another thread");
  check(r == HTS_BL_RESULT_DONE_HOST,
        "close(HARVEST): expected DONE_HOST, "
        "got %s",
        result_name(r));
  check(find_cookie(s.id, "sid") != NULL, "close(HARVEST) delivered no sid");
  /* An ended id: close() is a no-op and screenshot() answers NO_SESSION. */
  api->close(s.id, HTS_BL_CLOSE_HARVEST);
  snprintf(png, sizeof(png), "%s/ended.png", scratch);
  r = tapi->screenshot(s.id, png);
  if (!unsupported("screenshot", r))
    check(r == HTS_BL_RESULT_NO_SESSION,
          "NO_SESSION: screenshot() of an ended session answered %s",
          result_name(r));

  strcpy(cur_case, "discard");
  server_reset();
  memset(&s, 0, sizeof(s));
  r = session(&s, HTS_BL_PROFILE_MEMORY, "bl-host", url, ACT_CLOSE,
              "/protected", HTS_BL_CLOSE_DISCARD, &h);
  check(r == HTS_BL_RESULT_DISCARDED,
        "close(DISCARD): expected DISCARDED, "
        "got %s",
        result_name(r));
  check(count_kind(s.id, K_COOKIE, NULL) == 0,
        "DISCARDED: %d on_cookie call(s), want none",
        count_kind(s.id, K_COOKIE, NULL));
  api->forget("bl-host", HTS_BL_PROFILE_MEMORY, 2000);
}

static void case_browser_gone(void) {
  sess s;
  helper h;
  char url[600];
  int32_t r;

  strcpy(cur_case, "browser-gone");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  configure(NULL, NULL, 0);
  memset(&s, 0, sizeof(s));
  r = session(&s, HTS_BL_PROFILE_MEMORY, "bl-gone", url, ACT_KILL, "/protected",
              0, &h);
  check(r == HTS_BL_RESULT_BROWSER_GONE,
        "BROWSER_GONE: expected BROWSER_GONE after the browser was killed, "
        "got %s",
        result_name(r));
  check(count_kind(s.id, K_COOKIE, NULL) == 0,
        "BROWSER_GONE: %d on_cookie call(s), want none",
        count_kind(s.id, K_COOKIE, NULL));
  check(has_page(s.id, ready_str("https_bl")),
        "BROWSER_GONE: on_page did not report the sites seen so far");
  api->forget("bl-gone", HTS_BL_PROFILE_MEMORY, 2000);
}

static void case_crash(void) {
  sess s;
  helper h;
  char url[600];
  int32_t r;

  strcpy(cur_case, "renderer-crash");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  configure(NULL, NULL, 0);
  memset(&s, 0, sizeof(s));
  th.crash_on = "/protected";
  th.crash_result = HTS_BL_RESULT_NONE;
  r = session(&s, HTS_BL_PROFILE_MEMORY, "bl-crash", url, ACT_WAIT_CRASH,
              "/protected", HTS_BL_CLOSE_HARVEST, &h);
  th.crash_on = NULL;
  if (!unsupported("crash_renderer", th.crash_result)) {
    check(th.crash_result == HTS_BL_RESULT_OK,
          "crash_renderer() inside a callback answered %s",
          result_name(th.crash_result));
    check(saw_trace(s.id, HTS_BL_EV_RENDERER_CRASH),
          "renderer crash: no RENDERER_CRASH trace");
    check(count_kind(s.id, K_INFO, "renderer-crash") == 1,
          "renderer crash: on_info renderer-crash not reported");
    check(r == HTS_BL_RESULT_DONE_HOST && find_cookie(s.id, "sid") != NULL,
          "renderer crash: the window must stay open and still harvest "
          "(got %s)",
          result_name(r));
  }
  api->forget("bl-crash", HTS_BL_PROFILE_MEMORY, 2000);
}

/* Reentrancy: the BUSY column of the table, from inside on_open. */
static sess re_a, re_b;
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

  (void) s;
  check(api->cookies("bl-re", HTS_BL_PROFILE_MEMORY, cb_cookie, &re_a) ==
            HTS_BL_RESULT_BUSY,
        "BUSY: cookies() inside a callback was not refused");
  check(api->forget("bl-re-other", HTS_BL_PROFILE_MEMORY, 0) ==
            HTS_BL_RESULT_BUSY,
        "BUSY: forget() inside a callback was not refused");
  request_init(&req, &re_b, HTS_BL_PROFILE_MEMORY, "bl-re-x", NULL);
  r = api->run(&req);
  check(r == HTS_BL_RESULT_BUSY, "BUSY: run() inside a callback answered %s",
        result_name(r));
  r = tapi->configure(&config);
  check(r == HTS_BL_RESULT_BUSY,
        "BUSY: test configure() inside a callback answered %s", result_name(r));
  r = tapi->screenshot(re_a.id, "unused.png");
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
  /* open() is allowed here; its callbacks start after this one returns. */
  request_init(&req, &re_b, HTS_BL_PROFILE_MEMORY, "bl-re-b", NULL);
  re_b.self_close_on_open = 1;
  re_b.on_finished_hook = re_b_finished;
  th.in_my_open = 1;
  bid = api->open(&req, &r);
  th.in_my_open = 0;
  re_b_opened_inside_open = re_b.opened;
  check(bid != 0, "open() inside a callback answered %s", result_name(r));
}

static void case_reentrancy(void) {
  int32_t r;
  hts_browser_login_request req;

  strcpy(cur_case, "reentrancy");
  configure(NULL, NULL, 0);
  th.probe_open = 1;
  th.probed = 0;
  memset(&re_a, 0, sizeof(re_a));
  re_a.on_open_hook = re_a_open;
  request_init(&req, &re_a, HTS_BL_PROFILE_MEMORY, "bl-re", NULL);
  re_a.on_open_hook = re_a_open;
  r = api->run(&req);
  th.probe_open = 0;
  check_session(&re_a, r);
  check(r == HTS_BL_RESULT_DISCARDED, "session A: expected DISCARDED, got %s",
        result_name(r));
  check(!re_b_opened_inside_open,
        "open() ran the new session's on_open before it returned");
  check(re_b.finished == 1 && re_b.result == HTS_BL_RESULT_DISCARDED,
        "session B opened from a callback: finished %d result %s",
        re_b.finished, result_name(re_b.result));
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

/* Disk scan of the scratch tree for any of NEEDLES. */
static int scan_dir(const char *dir, const char *const *needles, char *hit,
                    size_t hit_size) {
#ifdef _WIN32
  char pattern[1200];
  WIN32_FIND_DATAA fd;
  HANDLE h;
  int found = 0;

  snprintf(pattern, sizeof(pattern), "%s\\*", dir);
  h = FindFirstFileA(pattern, &fd);
  if (h == INVALID_HANDLE_VALUE)
    return 0;
  do {
    char path[1200];

    if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
      continue;
    snprintf(path, sizeof(path), "%s\\%s", dir, fd.cFileName);
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
      found = scan_dir(path, needles, hit, hit_size);
    else {
#else
  DIR *d = opendir(dir);
  struct dirent *e;
  int found = 0;

  if (d == NULL)
    return 0;
  while (!found && (e = readdir(d)) != NULL) {
    char path[1200];
    struct stat st;

    if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
      continue;
    snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
    if (lstat(path, &st) != 0)
      continue;
    if (S_ISDIR(st.st_mode))
      found = scan_dir(path, needles, hit, hit_size);
    else if (S_ISREG(st.st_mode)) {
#endif
      FILE *f = fopen(path, "rb");
      static char buf[1 << 20];
      size_t n, i, j;

      if (f == NULL)
        continue;
      while (!found && (n = fread(buf, 1, sizeof(buf), f)) > 0)
        for (i = 0; needles[i] != NULL && !found; i++) {
          size_t len = strlen(needles[i]);

          for (j = 0; len > 0 && j + len <= n; j++)
            if (memcmp(buf + j, needles[i], len) == 0) {
              snprintf(hit, hit_size, "%s in %s", needles[i], path);
              found = 1;
              break;
            }
        }
      fclose(f);
    }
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
  char values[16][96];
  const char *needles[17];
  char sid[96];
} leftovers;

static void read_leftovers(leftovers *l) {
  bl_json *state = server_json("/state");
  const bl_json *values = bl_json_get(last_issued(state), "cookies");
  const char *marker = bl_json_str(state, "storage_marker");
  size_t i, n = 0;

  memset(l, 0, sizeof(*l));
  for (i = 0; values != NULL && i < values->count && n < 15; i++)
    if (values->items[i]->type == BL_J_STR) {
      snprintf(l->values[n], sizeof(l->values[n]), "%s", values->items[i]->str);
      l->needles[n] = l->values[n];
      n++;
    }
  if (marker != NULL) {
    snprintf(l->values[n], sizeof(l->values[n]), "%s", marker);
    l->needles[n] = l->values[n];
    n++;
  }
  l->needles[n] = NULL;
  snprintf(l->sid, sizeof(l->sid), "%s",
           values != NULL && bl_json_str(values, "sid") != NULL
               ? bl_json_str(values, "sid")
               : "");
  bl_json_free(state);
}

static void login_with_storage(int32_t mode, const char *profile) {
  sess s;
  char url[600], done[600];
  int32_t r;

  url_of(url, sizeof(url), "https_bl", "/login?next=%2Fstorage%3Fset%3D1");
  url_of(done, sizeof(done), "https_bl", "/storage?set=1");
  server_reset();
  configure(done, NULL, 0);
  memset(&s, 0, sizeof(s));
  r = session(&s, mode, profile, url, ACT_NONE, NULL, 0, NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON,
        "login with a storage marker: expected DONE_BUTTON, got %s",
        result_name(r));
}

/* Loads /storage again and returns the server's state after its report. */
static bl_json *reload_storage(int32_t mode, const char *profile) {
  sess s;
  char url[600];

  url_of(url, sizeof(url), "https_bl", "/storage");
  bl_json_free(server_json("/state?reset=1"));
  configure(NULL, NULL, 0);
  memset(&s, 0, sizeof(s));
  session(&s, mode, profile, url, ACT_WAIT_STORAGE, "/storage",
          HTS_BL_CLOSE_DISCARD, NULL);
  return server_json("/state");
}

static int sid_seen(const bl_json *state, const char *sid) {
  const char *h = bl_json_str(bl_json_get(state, "cookie_header"), "/storage");

  return h != NULL && sid[0] != '\0' && strstr(h, sid) != NULL;
}

static const char *storage_status(const bl_json *state) {
  const char *st = bl_json_str(bl_json_get(state, "storage_seen"), "status");

  return st != NULL ? st : "(no report)";
}

static int32_t HTS_BL_CALL count_sid(void *ctx,
                                     const hts_browser_login_cookie *c) {
  if (c->name != NULL && strcmp(c->name, "sid") == 0)
    (*(int *) ctx)++;
  return 1;
}

static int32_t HTS_BL_CALL count_login(void *ctx,
                                       const hts_browser_login_cookie *c) {
  static const char *const names[] = {"sid",       "persist",   "domcookie",
                                      "strict",    "jsvisible", "nonesecure",
                                      "secureonly"};
  size_t i;
  char *out = ctx;

  for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
    if (c->name != NULL && strcmp(c->name, names[i]) == 0 &&
        strlen(out) + strlen(names[i]) + 2 < 256) {
      strcat(out, " ");
      strcat(out, names[i]);
    }
  return 1;
}

static void case_profiles(void) {
  leftovers l;
  char hit[1400], folder[1100], keep[1100], fresh[1100], mem[64];
  int32_t r;
  int sids = 0;
  bl_json *st;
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
      "TMPDIR",
#endif
      NULL};
  size_t i;

  strcpy(cur_case, "profiles");
  for (i = 0; vars[i] != NULL; i++) {
    const char *v = getenv(vars[i]);

    if (!check(v != NULL && strncmp(v, scratch, strlen(scratch)) == 0,
               "disk check: %s is not inside the scratch folder %s", vars[i],
               scratch))
      return;
  }

  /* MEMORY first, while nothing else wrote login data to disk. */
  strcpy(cur_case, "memory");
  snprintf(mem, sizeof(mem), "bl-mem-%d", (int) time(NULL));
  login_with_storage(HTS_BL_PROFILE_MEMORY, mem);
  read_leftovers(&l);
  check(l.needles[0] != NULL && l.needles[7] != NULL,
        "MEMORY: the server issued no login or no storage marker");
  r = tapi->storage(mem, HTS_BL_PROFILE_MEMORY, folder, sizeof(folder));
  if (!unsupported("storage", r))
    check(r == HTS_BL_RESULT_OK && folder[0] == '\0',
          "MEMORY: storage() answered %s \"%s\", want OK \"\"", result_name(r),
          r == HTS_BL_RESULT_OK ? folder : "");
  check(!scan_dir(scratch, l.needles, hit, sizeof(hit)),
        "MEMORY: a login value is on disk: %s", hit);
  r = api->cookies(mem, HTS_BL_PROFILE_MEMORY, count_sid, &sids);
  check(r == HTS_BL_RESULT_OK && sids == 1,
        "MEMORY: cookies() with no window answered %s with %d sid",
        result_name(r), sids);
  check(api->forget(mem, HTS_BL_PROFILE_MEMORY, 2000) == HTS_BL_RESULT_OK,
        "MEMORY: forget() failed");
  sids = 0;
  api->cookies(mem, HTS_BL_PROFILE_MEMORY, count_sid, &sids);
  check(sids == 0, "MEMORY: forget() left the sid");

  /* KEEP: the positive control proves the scan can see a value. */
  strcpy(cur_case, "keep");
  snprintf(keep, sizeof(keep), "%s/home/blprofiles/keep", scratch);
  login_with_storage(HTS_BL_PROFILE_KEEP, keep);
  read_leftovers(&l);
  check(scan_dir(scratch, l.needles, hit, sizeof(hit)),
        "KEEP control: no login value and no storage marker found on disk, "
        "so the MEMORY disk check proves nothing");
  r = tapi->storage(keep, HTS_BL_PROFILE_KEEP, folder, sizeof(folder));
  if (!unsupported("storage", r))
    check(r == HTS_BL_RESULT_OK && folder[0] != '\0',
          "KEEP: storage() answered %s", result_name(r));
  st = reload_storage(HTS_BL_PROFILE_KEEP, keep);
  check(sid_seen(st, l.sid), "KEEP: the server did not see the kept sid");
  check(strcmp(storage_status(st), "PRESENT") == 0,
        "KEEP: localStorage marker status %s, want PRESENT",
        storage_status(st));
  bl_json_free(st);

  strcpy(cur_case, "too-small");
  memset(folder, 'X', sizeof(folder));
  r = tapi->storage(keep, HTS_BL_PROFILE_KEEP, folder, 4);
  if (!unsupported("storage", r))
    check(r == HTS_BL_RESULT_TOO_SMALL && folder[0] == 'X' && folder[3] == 'X',
          "TOO_SMALL: storage() into 4 bytes answered %s and %s the buffer",
          result_name(r), folder[0] == 'X' ? "kept" : "wrote");
  strcpy(cur_case, "keep");
  check(api->forget(keep, HTS_BL_PROFILE_KEEP, 2000) == HTS_BL_RESULT_OK,
        "KEEP: forget() failed");

  /* FRESH: the server must see nothing the last session kept. */
  strcpy(cur_case, "fresh");
  snprintf(fresh, sizeof(fresh), "%s/home/blprofiles/fresh", scratch);
  login_with_storage(HTS_BL_PROFILE_FRESH, fresh);
  read_leftovers(&l);
  st = reload_storage(HTS_BL_PROFILE_FRESH, fresh);
  check(!sid_seen(st, l.sid),
        "FRESH: the server saw the last session's sid cookie");
  check(strcmp(storage_status(st), "EMPTY") == 0,
        "FRESH: localStorage marker survived (status %s)", storage_status(st));
  bl_json_free(st);
  api->forget(fresh, HTS_BL_PROFILE_FRESH, 2000);
}

static void case_redirects(void) {
  sess s;
  char url[600], done[600], other[300];
  bl_json *log;
  size_t i;
  int32_t r;

  strcpy(cur_case, "cross-origin");
  server_reset();
  url_of(url, sizeof(url), "http_localhost", "/xorigin");
  url_of(done, sizeof(done), "http_localhost", "/xorigin/home");
  configure(done, NULL, 0);
  memset(&s, 0, sizeof(s));
  r = session(&s, HTS_BL_PROFILE_MEMORY, "bl-xo", url, ACT_NONE, NULL, 0, NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON, "expected DONE_BUTTON, got %s",
        result_name(r));
  check(has_page(s.id, ready_str("http_localhost")),
        "on_page did not report %s", ready_str("http_localhost"));
  if (eng->redirect_sites)
    check(has_page(s.id, ready_str("http")),
          "on_page did not report the redirect's other origin %s",
          ready_str("http"));
  snprintf(other, sizeof(other), "%s", ready_str("http") + strlen("http://"));
  log = server_json("/log");
  for (i = 0; log != NULL && i < log->count; i++) {
    const bl_json *e = log->items[i];
    const char *host = bl_json_str(e, "host");
    const bl_json *ck = bl_json_get(e, "cookies");

    if (host != NULL && strcmp(host, other) == 0)
      check(ck != NULL && ck->count == 0,
            "a cookie of localhost reached the other origin %s", host);
  }
  bl_json_free(log);
  api->forget("bl-xo", HTS_BL_PROFILE_MEMORY, 2000);

  strcpy(cur_case, "http-to-https");
  server_reset();
  url_of(url, sizeof(url), "http_bl", "/to-https?next=/protected");
  url_of(done, sizeof(done), "https_bl", "/protected");
  configure(done, NULL, 0);
  memset(&s, 0, sizeof(s));
  r = session(&s, HTS_BL_PROFILE_MEMORY, "bl-tls", url, ACT_NONE, NULL, 0,
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON, "expected DONE_BUTTON, got %s",
        result_name(r));
  check(has_page(s.id, ready_str("https_bl")), "on_page did not report %s",
        ready_str("https_bl"));
  if (eng->redirect_sites)
    check(has_page(s.id, ready_str("http_bl")),
          "on_page did not report the http site %s before the redirect",
          ready_str("http_bl"));
  check(find_cookie(s.id, "secureonly") != NULL,
        "no Secure cookie after the move to https");
  api->forget("bl-tls", HTS_BL_PROFILE_MEMORY, 2000);
}

static void case_logout(void) {
  sess s;
  char url[600], left[256] = "";
  bl_json *st;
  const bl_json *n;
  int32_t r;

  strcpy(cur_case, "logout");
  server_reset();
  url_of(url, sizeof(url), "https_bl", "/protected");
  configure(url, NULL, 0);
  memset(&s, 0, sizeof(s));
  session(&s, HTS_BL_PROFILE_MEMORY, "bl-out", url, ACT_NONE, NULL, 0, NULL);
  url_of(url, sizeof(url), "https_bl", "/logout");
  configure(url, NULL, 0);
  memset(&s, 0, sizeof(s));
  r = session(&s, HTS_BL_PROFILE_MEMORY, "bl-out", url, ACT_NONE, NULL, 0,
              NULL);
  check(r == HTS_BL_RESULT_DONE_BUTTON, "/logout: expected DONE_BUTTON, got %s",
        result_name(r));
  r = api->cookies("bl-out", HTS_BL_PROFILE_MEMORY, count_login, left);
  check(r == HTS_BL_RESULT_OK && left[0] == '\0',
        "/logout: cookie(s)%s survived the deletion", left);
  api->forget("bl-out", HTS_BL_PROFILE_MEMORY, 2000);

  /* /expire ends every session on the server, not only the caller's. */
  strcpy(cur_case, "expire");
  url_of(url, sizeof(url), "https_bl", "/protected");
  configure(url, NULL, 0);
  memset(&s, 0, sizeof(s));
  session(&s, HTS_BL_PROFILE_MEMORY, "bl-exp1", url, ACT_NONE, NULL, 0, NULL);
  memset(&s, 0, sizeof(s));
  session(&s, HTS_BL_PROFILE_MEMORY, "bl-exp2", url, ACT_NONE, NULL, 0, NULL);
  bl_json_free(server_json("/expire"));
  st = server_json("/state");
  n = bl_json_get(st, "sessions");
  check(n != NULL && n->type == BL_J_NUM && n->num == 0,
        "/expire left %d server session(s)", n != NULL ? (int) n->num : -1);
  bl_json_free(st);
  api->forget("bl-exp1", HTS_BL_PROFILE_MEMORY, 2000);
  api->forget("bl-exp2", HTS_BL_PROFILE_MEMORY, 2000);
}

static void case_absent_forced(void) {
  hts_browser_login_request req;
  sess s;
  int32_t r = HTS_BL_RESULT_NONE;
  hts_browser_login_id id;

  strcpy(cur_case, "force-absent");
  if (configure(NULL, NULL, 1) != HTS_BL_RESULT_OK)
    return;
  check(api->available(NULL, 0) == 0,
        "NO_RUNTIME: available() answered 1 under force_absent");
  request_init(&req, &s, HTS_BL_PROFILE_MEMORY, "bl-absent", NULL);
  id = api->open(&req, &r);
  if (id != 0)
    api->close(id, HTS_BL_CLOSE_DISCARD);
  check(id == 0 && r == HTS_BL_RESULT_NO_RUNTIME,
        "NO_RUNTIME: open() under force_absent answered %s", result_name(r));
  configure(NULL, NULL, 0);
  check(api->available(NULL, 0) == 1,
        "available() still answers 0 once force_absent is cleared");
}

static void case_absent_env(void) {
  hts_browser_login_request req;
  sess s;
  int32_t r = HTS_BL_RESULT_NONE;
  hts_browser_login_id id;

  strcpy(cur_case, "runtime-absent");
  check(api->available(NULL, 0) == 0,
        "runtime absent: available() answered 1 with the runtime folder "
        "pointed at an empty folder");
  request_init(&req, &s, HTS_BL_PROFILE_MEMORY, "bl-absent", NULL);
  id = api->open(&req, &r);
  if (id != 0)
    api->close(id, HTS_BL_CLOSE_DISCARD);
  check(id == 0 && (r == HTS_BL_RESULT_NO_RUNTIME ||
                    (eng->absent_no_browser && r == HTS_BL_RESULT_NO_BROWSER)),
        "runtime absent: open() answered %s, want NO_RUNTIME", result_name(r));
}

static void case_accept_language(void) {
  int32_t r;

  strcpy(cur_case, "accept-language");
  memset(&config, 0, sizeof(config));
  config.size = sizeof(config);
  config.on_trace = cb_trace;
  config.accept_language = "fr-FR";
  r = tapi->configure(&config);
  if (!unsupported("accept_language", r))
    check(r == HTS_BL_RESULT_OK, "configure(accept_language) answered %s",
          result_name(r));
  configure(NULL, NULL, 0);
}

static void case_screenshot(void) {
  hts_browser_login_request req;
  sess s, t;
  char png[1100], url[600];
  unsigned char magic[8] = {0};
  FILE *f;
  int32_t r = HTS_BL_RESULT_NONE;
  hts_browser_login_id id;
  int i;

  strcpy(cur_case, "screenshot");
  configure(NULL, NULL, 0);
  url_of(url, sizeof(url), "https_bl", "/");
  request_init(&req, &s, HTS_BL_PROFILE_MEMORY, "bl-shot", url);
  id = api->open(&req, &r);
  if (!check(id != 0, "open() answered %s", result_name(r)))
    return;
  check(!s.opened, "open() ran on_open before it returned");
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
  /* Pump with short self-closing sessions until the first one ends. */
  for (i = 0; i < 50 && !s.finished; i++) {
    memset(&t, 0, sizeof(t));
    t.self_close_on_open = 1;
    session(&t, HTS_BL_PROFILE_MEMORY, "bl-shot-pump", NULL, ACT_NONE, NULL, 0,
            NULL);
  }
  check(s.finished == 1 && s.result == HTS_BL_RESULT_DISCARDED,
        "the screenshot session never ended as DISCARDED (%s)",
        result_name(s.result));
  api->forget("bl-shot", HTS_BL_PROFILE_MEMORY, 2000);
  api->forget("bl-shot-pump", HTS_BL_PROFILE_MEMORY, 2000);
}

static void untriggerable(void) {
  strcpy(cur_case, "results");
  skip("NO_WINDOW, NO_BROWSER and DEFERRED have no generic trigger");
#ifndef _WIN32
  skip("NO_APARTMENT is Windows only");
#endif
}

static char *read_file(const char *path) {
  FILE *f = fopen(path, "rb");
  char *buf;
  long n;

  if (f == NULL)
    return NULL;
  fseek(f, 0, SEEK_END);
  n = ftell(f);
  fseek(f, 0, SEEK_SET);
  buf = n >= 0 ? malloct((size_t) n + 1) : NULL;
  if (buf != NULL) {
    if (fread(buf, 1, (size_t) n, f) != (size_t) n)
      n = 0;
    buf[n] = '\0';
  }
  fclose(f);
  return buf;
}

static void usage(void) {
  fprintf(stderr,
          "usage: blsuite --ready FILE --scratch DIR [--backend LIB]\n"
          "               [--engine fake|webview2|qt|wkwebview] "
          "[--absent-leg]\n"
          "       blsuite --probe-tls: exit 0 when the fake speaks https\n");
}

int main(int argc, char **argv) {
  const char *ready_file = NULL, *backend = NULL, *engine_name = NULL;
  int absent_leg = 0, i;
  hts_browser_login_get_fn get = NULL;
  hts_browser_login_get_test_fn get_test = NULL;
  char *line;
  const char *script_path;

  for (i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--ready") == 0 && i + 1 < argc)
      ready_file = argv[++i];
    else if (strcmp(argv[i], "--scratch") == 0 && i + 1 < argc)
      snprintf(scratch, sizeof(scratch), "%s", argv[++i]);
    else if (strcmp(argv[i], "--backend") == 0 && i + 1 < argc)
      backend = argv[++i];
    else if (strcmp(argv[i], "--engine") == 0 && i + 1 < argc)
      engine_name = argv[++i];
    else if (strcmp(argv[i], "--absent-leg") == 0)
      absent_leg = 1;
    else if (strcmp(argv[i], "--probe-tls") == 0)
      return bl_http_has_tls() ? 0 : 1;
    else {
      usage();
      return 2;
    }
  }
  if (ready_file == NULL || scratch[0] == '\0') {
    usage();
    return 2;
  }
  if (engine_name == NULL)
    engine_name = backend == NULL ? "fake" : "";
  for (i = 0; i < (int) (sizeof(engines) / sizeof(engines[0])); i++)
    if (strcmp(engines[i].name, engine_name) == 0)
      eng = &engines[i];
  if (eng == NULL) {
    fprintf(stderr, "blsuite: --engine must name a row of the skip table\n");
    return 2;
  }
  lock_init();
  gui = self_tid();
#ifdef _WIN32
  {
    WSADATA wsa;

    WSAStartup(MAKEWORD(2, 2), &wsa);
  }
#endif
  line = read_file(ready_file);
  ready = bl_json_parse(line);
  freet(line);
  script_path = bl_json_str(ready, "automation_script");
  automation = script_path != NULL ? read_file(script_path) : NULL;
  if (ready == NULL || automation == NULL) {
    fprintf(stderr, "blsuite: cannot read the ready file or the script\n");
    return 2;
  }

  if (absent_leg) {
    char empty[1100];

    if (!eng->absent_leg) {
      strcpy(cur_case, "runtime-absent");
      skip("%s has no runtime folder variable", eng->name);
      return 0;
    }
    snprintf(empty, sizeof(empty), "%s/empty-runtime", scratch);
#ifdef _WIN32
    CreateDirectoryA(empty, NULL);
    SetEnvironmentVariableA("WEBVIEW2_BROWSER_EXECUTABLE_FOLDER", empty);
    SetEnvironmentVariableA("QTWEBENGINEPROCESS_PATH", empty);
#else
    mkdir(empty, 0700);
    setenv("WEBVIEW2_BROWSER_EXECUTABLE_FOLDER", empty, 1);
    setenv("QTWEBENGINEPROCESS_PATH", empty, 1);
#endif
  }

  if (backend != NULL) {
#ifdef _WIN32
    HMODULE lib = LoadLibraryA(backend);

    if (lib != NULL) {
      get = (hts_browser_login_get_fn) (void (*)(void)) GetProcAddress(
          lib, HTS_BROWSER_LOGIN_ENTRY);
      get_test = (hts_browser_login_get_test_fn) (void (*)(
          void)) GetProcAddress(lib, HTS_BROWSER_LOGIN_TEST_ENTRY);
    }
#else
    void *lib = dlopen(backend, RTLD_NOW | RTLD_LOCAL);

    if (lib != NULL) {
      *(void **) &get = dlsym(lib, HTS_BROWSER_LOGIN_ENTRY);
      *(void **) &get_test = dlsym(lib, HTS_BROWSER_LOGIN_TEST_ENTRY);
    }
#endif
    if (get == NULL || get_test == NULL) {
      fprintf(stderr, "blsuite: %s exports no %s and %s\n", backend,
              HTS_BROWSER_LOGIN_ENTRY, HTS_BROWSER_LOGIN_TEST_ENTRY);
      return 2;
    }
  } else {
#ifdef _WIN32
    fprintf(stderr, "blsuite: no built-in backend on Windows\n");
    return 2;
#else
    get = blfake_get;
    get_test = blfake_get_test;
#endif
  }
  api = get(HTS_BROWSER_LOGIN_ABI);
  tapi = get_test(HTS_BROWSER_LOGIN_ABI);
  if (api == NULL || tapi == NULL) {
    fprintf(stderr, "blsuite: the backend serves no ABI %d table\n",
            HTS_BROWSER_LOGIN_ABI);
    return 2;
  }

  case_abi(get, get_test);
  if (absent_leg) {
    case_absent_env();
  } else {
    case_bad_request();
    case_done();
    case_window();
    case_host_close();
    case_browser_gone();
    case_crash();
    case_reentrancy();
    case_profiles();
    case_redirects();
    case_logout();
    case_absent_forced();
    case_accept_language();
    case_screenshot();
    untriggerable();
  }
  tapi->configure(NULL);
  strcpy(cur_case, "summary");
  printf("%s summary: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
  bl_json_free(ready);
  freet(automation);
  return failures ? 1 : 0;
}
