/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A fake in-process browser-login backend for the conformance suite. It speaks
   HTTP to the test server, keeps a cookie jar and a localStorage marker per
   profile, runs a child process as its "browser", and emulates the few page
   scripts the server serves. BLFAKE_MUTANT=<name> plants one defect. */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#ifndef _WIN32

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "htssafe.h"
#include "htsctype.h"
#include "blhttp.h"
#include "blfake.h"

typedef struct ck {
  char *name, *value, *domain, *path;
  int32_t secure, http_only, host_only, same_site;
  int64_t expires;
} ck;

typedef struct profile {
  int memory; /* MEMORY profile, else a folder */
  char *key;  /* folder or name */
  ck *jar;
  size_t count;
  char *marker; /* localStorage */
  int forgetting;
  struct profile *next;
} profile;

typedef struct session {
  hts_browser_login_id id;
  pthread_t gui;
  hts_browser_login_request req;
  char *url, *profile_name;
  profile *prof;
  int opened, ending, finished;
  int harvest_dropped;  /* mutant close-while-ending-drops */
  const char *host_url; /* mutant request-not-copied: the host's own copy */
  int32_t result;
  pid_t child;
  int nav_pending, redirects, crash_pending;
  int submits; /* login forms posted, capped so a login loop cannot flood */
  int popup_done;             /* mutant popup-done-prefix-late */
  struct timespec late_done;  /* mutant r6-late-done: when it ends, or zero */
  int32_t late_result;        /* how it ends then */
  struct timespec late_close; /* mutant r7-late-close: when, or zero */
  bl_url late_close_page;     /* the opener page that sees the close */
  bl_url nav;
  char *post;
  char **sites;
  size_t site_count;
  char final_url[2200];
} session;

static pthread_mutex_t q_lock = PTHREAD_MUTEX_INITIALIZER;
/* Recursive, so a mutant that lets a pumping call nest fails a check rather
   than deadlock. */
static pthread_mutex_t big_lock;
static pthread_once_t big_lock_once = PTHREAD_ONCE_INIT;

static void big_lock_init(void) {
  pthread_mutexattr_t a;

  pthread_mutexattr_init(&a);
  pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
  pthread_mutex_init(&big_lock, &a);
  pthread_mutexattr_destroy(&a);
}

static struct {
  hts_browser_login_id id;
  int32_t mode;
} queue[256];

static size_t queue_len;
static hts_browser_login_id next_id = 1;
static session *live[64];
static size_t live_count;

/* Results of ended sessions, so run() can read its own after the sweep. */
static struct {
  hts_browser_login_id id;
  int32_t result;
} ended[64];

static size_t ended_next;

/* The heartbeat a staying popup's page polls while its session lives. */
static struct {
  hts_browser_login_id owner; /* 0: no popup polls */
  bl_url url;
  struct timespec last;
  int blank; /* is the popup an about:blank one? */
} beat;
static int cb_depth, pumping, in_api, in_trace, in_available, in_on_open,
    in_end, in_forget;
static int32_t trace_ev; /* the innermost on_trace's event */
static pthread_t gui_thread, main_thread;
/* Profile keys forget() saw, for the mutant open-after-forget-busy. */
static char forgotten[64][1024];
static size_t forgotten_count;
/* A cookie cookies() hands over late, for the mutant cookies-after-return. */
static hts_browser_login_cookie_fn late_fn;
static hts_browser_login_finished_fn late_fin_fn;
static void *late_fin_ctx;
static int32_t late_fin_result;
static hts_browser_login_id late_fin_id;
static void *late_ctx;
static ck late_ck;
/* An ended session that a mutant traces again, and in how many pumps. */
static hts_browser_login_id late_trace_id;
static int late_trace_wait;
/* The first ended session, called again at the next on_open by r7 mutants. */
static hts_browser_login_request r7_req;
static hts_browser_login_id r7_id;
static char r7_ua[256], r7_site[256];
static int r7_state; /* 1 armed, 2 fired */
static profile *profiles;
static char mutant[64];

static struct {
  int32_t force_absent, width, height;
  hts_browser_login_trace_fn on_trace;
  void *trace_ctx;
  char *accept_language, *user_agent, *automation, *done_prefix;
  const char *borrowed_ua; /* mutant configure-not-copied */
} cfg;

static int is_mutant(const char *name) { return strcmp(mutant, name) == 0; }

/* Sets T to MS milliseconds from now. */
static void deadline_in(struct timespec *t, long ms) {
  clock_gettime(CLOCK_MONOTONIC, t);
  t->tv_nsec += (ms % 1000) * 1000000L;
  t->tv_sec += ms / 1000 + t->tv_nsec / 1000000000L;
  t->tv_nsec %= 1000000000L;
}

/* Has the deadline T, if set, passed? */
static int deadline_passed(const struct timespec *t) {
  struct timespec now;

  if (t->tv_sec == 0)
    return 0;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return now.tv_sec > t->tv_sec ||
         (now.tv_sec == t->tv_sec && now.tv_nsec >= t->tv_nsec);
}

static char *dupe(const char *s) { return s != NULL ? strdupt(s) : NULL; }

/* Every callback goes through cb_depth, so BUSY sees "inside a callback". */
static void trace(hts_browser_login_id id, int32_t ev, const char *url,
                  int32_t status, const char *detail) {
  if (cfg.on_trace == NULL ||
      (ev == HTS_BL_EV_COOKIE && is_mutant("no-cookie-trace")) ||
      (ev == HTS_BL_EV_PROFILE_CREATED && is_mutant("no-created-trace")) ||
      (ev == HTS_BL_EV_PROFILE_DESTROYED && is_mutant("no-destroyed-trace")) ||
      (ev == HTS_BL_EV_OPEN && is_mutant("no-open-trace")) ||
      (ev == HTS_BL_EV_NAV_START && is_mutant("no-nav-start-trace")))
    return;
  if (ev == HTS_BL_EV_NAV_DONE && status > 0 && is_mutant("nav-status-0"))
    status = 0;
  cb_depth++;
  in_trace++;
  trace_ev = ev;
  cfg.on_trace(cfg.trace_ctx, id, ev, url, status, detail);
  in_trace--;
  cb_depth--;
}

static int64_t now_s(void) { return (int64_t) time(NULL); }

static void ck_free(ck *c) {
  freet(c->name);
  freet(c->value);
  freet(c->domain);
  freet(c->path);
}

static void jar_clear(profile *p) {
  size_t i;

  for (i = 0; i < p->count; i++)
    ck_free(&p->jar[i]);
  freet(p->jar);
  p->count = 0;
}

static void mkdirs(const char *path) {
  char buf[1024];
  size_t i;

  snprintf(buf, sizeof(buf), "%s", path);
  for (i = 1; buf[i] != '\0'; i++)
    if (buf[i] == '/') {
      buf[i] = '\0';
      mkdir(buf, 0700);
      buf[i] = '/';
    }
  mkdir(buf, 0700);
}

static void rmtree(const char *path) {
  DIR *d = opendir(path);
  struct dirent *e;

  if (d != NULL) {
    while ((e = readdir(d)) != NULL) {
      char sub[1024];
      struct stat st;

      if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
        continue;
      snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
      if (lstat(sub, &st) == 0 && S_ISDIR(st.st_mode))
        rmtree(sub);
      else
        unlink(sub);
    }
    closedir(d);
  }
  rmdir(path);
}

/* The fixed folder of mutant memory-in-var-tmp, gone at exit. */
static const char *var_tmp_dir(void) {
  static char dir[64];

  snprintf(dir, sizeof(dir), "/var/tmp/blfake-memory-%ld", (long) getpid());
  return dir;
}

static void var_tmp_remove(void) { rmtree(var_tmp_dir()); }

static void save_file(const char *dir, const profile *p) {
  char path[1100];
  FILE *f;
  size_t i;

  mkdirs(dir);
  snprintf(path, sizeof(path), "%s/blfake-cookies.txt", dir);
  f = fopen(path, "w");
  if (f == NULL)
    return;
  for (i = 0; i < p->count; i++) {
    const ck *c = &p->jar[i];

    fprintf(f, "%s\t%s\t%s\t%s\t%d\t%d\t%d\t%d\t%lld\n", c->name, c->value,
            c->domain, c->path, (int) c->secure, (int) c->http_only,
            (int) c->host_only, (int) c->same_site, (long long) c->expires);
  }
  fclose(f);
  snprintf(path, sizeof(path), "%s/blfake-storage.txt", dir);
  if (p->marker == NULL) {
    unlink(path);
  } else if ((f = fopen(path, "w")) != NULL) {
    fprintf(f, "%s\n", p->marker);
    fclose(f);
  }
}

static void save(const profile *p) {
  if (p->memory) {
    const char *run = getenv("XDG_RUNTIME_DIR");
    char dir[1024];

    if (is_mutant("memory-cwd"))
      save_file(p->key, p);
    if (is_mutant("memory-transient-file") && run != NULL) {
      snprintf(dir, sizeof(dir), "%s/blfake-transient", run);
      save_file(dir, p);
    }
    if (is_mutant("memory-in-var-tmp") || is_mutant("r7-big-leak") ||
        is_mutant("r8-tail-leak") || is_mutant("r8-deep-leak")) {
      static int armed;

      /* r8-deep-leak nests the files as Chromium does its profile. */
      snprintf(dir, sizeof(dir), "%s%s", var_tmp_dir(),
               is_mutant("r8-deep-leak") ? "/Default/Network" : "");
      save_file(dir, p);
      if (!armed++)
        atexit(var_tmp_remove);
    }
    if (is_mutant("r8-tail-leak")) {
      static const char *const names[] = {"blfake-cookies.txt",
                                          "blfake-storage.txt"};
      size_t i;

      /* Move each file's text to 9 MiB in, past a scan of the first 8. */
      for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        char text[65536];
        size_t n = 0;
        FILE *f;

        snprintf(dir, sizeof(dir), "%s/%s", var_tmp_dir(), names[i]);
        if ((f = fopen(dir, "rb")) != NULL) {
          n = fread(text, 1, sizeof(text), f);
          fclose(f);
        }
        if (n > 0 && (f = fopen(dir, "wb")) != NULL) {
          if (fseek(f, 9L << 20, SEEK_SET) == 0)
            (void) !fwrite(text, 1, n, f);
          fclose(f);
        }
      }
    }
    if (is_mutant("r7-big-leak")) {
      static const char *const names[] = {"blfake-cookies.txt",
                                          "blfake-storage.txt"};
      size_t i;

      /* Grow each file past 9 MiB, so a scan that skips big files misses it. */
      for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        snprintf(dir, sizeof(dir), "%s/%s", var_tmp_dir(), names[i]);
        (void) !truncate(dir, (off_t) 10 << 20);
      }
    }
    if (is_mutant("memory-runtime-dir") && run != NULL) {
      snprintf(dir, sizeof(dir), "%s/blfake-memory", run);
      save_file(dir, p);
    }
    if (is_mutant("memory-writes-disk")) {
      const char *cache = getenv("XDG_CACHE_HOME");
      char dir[1024];

      snprintf(dir, sizeof(dir), "%s/blfake-memory",
               cache != NULL ? cache : "/tmp");
      save_file(dir, p);
    }
    return;
  }
  if (is_mutant("keep-not-on-disk"))
    return;
  save_file(p->key, p);
}

static void load(profile *p) {
  char path[1100], line[4096];
  FILE *f;

  jar_clear(p);
  freet(p->marker);
  snprintf(path, sizeof(path), "%s/blfake-cookies.txt", p->key);
  if (!is_mutant("keep-forgets-cookies") && (f = fopen(path, "r")) != NULL) {
    while (fgets(line, sizeof(line), f) != NULL) {
      char *field[9], *save_ptr = NULL, *tok;
      int n = 0;
      ck *grown;

      line[strcspn(line, "\n")] = '\0';
      for (tok = strtok_r(line, "\t", &save_ptr); tok != NULL && n < 9;
           tok = strtok_r(NULL, "\t", &save_ptr))
        field[n++] = tok;
      if (n != 9)
        continue;
      grown = realloct(p->jar, (p->count + 1) * sizeof(*grown));
      if (grown == NULL)
        break;
      p->jar = grown;
      p->jar[p->count].name = strdupt(field[0]);
      p->jar[p->count].value = strdupt(field[1]);
      p->jar[p->count].domain = strdupt(field[2]);
      p->jar[p->count].path = strdupt(field[3]);
      p->jar[p->count].secure = atoi(field[4]);
      p->jar[p->count].http_only = atoi(field[5]);
      p->jar[p->count].host_only = atoi(field[6]);
      p->jar[p->count].same_site = atoi(field[7]);
      p->jar[p->count].expires = atoll(field[8]);
      p->count++;
    }
    fclose(f);
  }
  snprintf(path, sizeof(path), "%s/blfake-storage.txt", p->key);
  if (!is_mutant("keep-drops-storage") && (f = fopen(path, "r")) != NULL) {
    if (fgets(line, sizeof(line), f) != NULL) {
      line[strcspn(line, "\n")] = '\0';
      p->marker = strdupt(line);
    }
    fclose(f);
  }
}

static const char *default_key(int memory) {
  static char buf[1024];
  const char *home = getenv("HOME");

  if (memory)
    return "";
  snprintf(buf, sizeof(buf), "%s/.blfake-profile",
           home != NULL ? home : "/tmp");
  return buf;
}

static profile *find_profile(const char *key, int32_t mode, int create) {
  int memory = mode == HTS_BL_PROFILE_MEMORY;
  profile *p;

  if (key == NULL || (memory && is_mutant("memory-shared")))
    key = default_key(memory);
  for (p = profiles; p != NULL; p = p->next)
    if (p->memory == memory && strcmp(p->key, key) == 0)
      return p;
  if (!create)
    return NULL;
  p = calloct(1, sizeof(*p));
  if (p == NULL)
    return NULL;
  p->memory = memory;
  p->key = strdupt(key);
  p->next = profiles;
  profiles = p;
  return p;
}

static void drop_profile(profile *p) {
  profile **pp;

  for (pp = &profiles; *pp != NULL; pp = &(*pp)->next)
    if (*pp == p) {
      *pp = p->next;
      break;
    }
  jar_clear(p);
  freet(p->marker);
  freet(p->key);
  freet(p);
}

static int domain_match(const ck *c, const char *host) {
  size_t hl = strlen(host), dl = strlen(c->domain);

  if (strcmp(host, c->domain) == 0 || is_mutant("cookie-any-host"))
    return 1;
  return !c->host_only && hl > dl && host[hl - dl - 1] == '.' &&
         strcmp(host + hl - dl, c->domain) == 0;
}

static int alive(const ck *c) { return c->expires < 0 || c->expires > now_s(); }

static void cookie_header(const profile *p, const bl_url *u, char *out,
                          size_t size) {
  size_t i, len = 0;

  out[0] = '\0';
  for (i = 0; i < p->count; i++) {
    const ck *c = &p->jar[i];
    int n;

    if (!alive(c) || !domain_match(c, u->host) ||
        strncmp(u->path, c->path, strlen(c->path)) != 0 ||
        (c->secure && strcmp(u->scheme, "https") != 0))
      continue;
    n = snprintf(out + len, size - len, "%s%s=%s", len == 0 ? "Cookie: " : "; ",
                 c->name, c->value);
    if (n < 0 || (size_t) n >= size - len - 3) {
      out[len] = '\0';
      break;
    }
    len += (size_t) n;
  }
  if (len > 0)
    snprintf(out + len, size - len, "\r\n");
}

static void set_cookie(session *s, profile *p, const bl_url *u,
                       const char *line) {
  char buf[4096], *save_ptr = NULL, *tok, *eq;
  ck c;
  size_t i;
  int deleting = 0;

  memset(&c, 0, sizeof(c));
  c.expires = -1;
  c.same_site = HTS_BL_SAMESITE_UNKNOWN;
  c.host_only = 1;
  snprintf(buf, sizeof(buf), "%s", line);
  tok = strtok_r(buf, ";", &save_ptr);
  if (tok == NULL || (eq = strchr(tok, '=')) == NULL)
    return;
  *eq = '\0';
  c.name = dupe(tok);
  c.value = dupe(eq + 1);
  c.domain = dupe(u->host);
  c.path = dupe("/");
  while ((tok = strtok_r(NULL, ";", &save_ptr)) != NULL) {
    char *val;

    while (*tok == ' ')
      tok++;
    val = strchr(tok, '=');
    if (val != NULL)
      *val++ = '\0';
    if (hts_streq_ci(tok, "Domain") && val != NULL) {
      if (*val == '.')
        val++;
      freet(c.domain);
      c.domain = dupe(val);
      c.host_only = 0;
    } else if (hts_streq_ci(tok, "Path") && val != NULL) {
      freet(c.path);
      c.path = dupe(val);
    } else if (hts_streq_ci(tok, "Max-Age") && val != NULL) {
      long age = atol(val);

      if (age <= 0)
        deleting = 1;
      c.expires = now_s() + age;
    } else if (hts_streq_ci(tok, "Secure")) {
      c.secure = 1;
    } else if (hts_streq_ci(tok, "HttpOnly")) {
      c.http_only = 1;
    } else if (hts_streq_ci(tok, "SameSite") && val != NULL) {
      c.same_site = hts_streq_ci(val, "Strict") ? HTS_BL_SAMESITE_STRICT
                    : hts_streq_ci(val, "Lax")  ? HTS_BL_SAMESITE_LAX
                    : hts_streq_ci(val, "None") ? HTS_BL_SAMESITE_NONE
                                                : HTS_BL_SAMESITE_UNKNOWN;
    }
  }
  if (c.name == NULL || c.value == NULL || c.domain == NULL || c.path == NULL ||
      (deleting && is_mutant("ignores-deletion"))) {
    ck_free(&c);
    return;
  }
  for (i = 0; i < p->count; i++) {
    ck *old = &p->jar[i];

    if (strcmp(old->name, c.name) == 0 && strcmp(old->domain, c.domain) == 0 &&
        strcmp(old->path, c.path) == 0) {
      if (!deleting &&
          (is_mutant("stale-jar") ||
           (is_mutant("stale-jar-except-sid") && strcmp(c.name, "sid") != 0))) {
        ck_free(&c);
        return;
      }
      ck_free(old);
      p->jar[i] = p->jar[--p->count];
      break;
    }
  }
  if (!deleting) {
    ck *grown = realloct(p->jar, (p->count + 1) * sizeof(*grown));

    if (grown == NULL) {
      ck_free(&c);
      return;
    }
    p->jar = grown;
    p->jar[p->count++] = c;
    trace(s->id, HTS_BL_EV_COOKIE, NULL, 0, c.name);
  } else {
    ck_free(&c);
  }
  save(p);
}

static void to_api(const ck *c, hts_browser_login_cookie *out, char *dom,
                   size_t dom_size) {
  memset(out, 0, sizeof(*out));
  out->size = sizeof(*out);
  out->secure = c->secure;
  out->expires = c->expires;
  if (c->expires >= 0 && is_mutant("expires-ms"))
    out->expires = c->expires * 1000;
  out->name = c->name;
  out->value = c->value;
  snprintf(dom, dom_size, "%s%s", c->host_only ? "" : ".", c->domain);
  out->domain = dom;
  out->path = c->path;
  out->http_only = c->http_only;
  out->host_only = is_mutant("host-only-zero") ? 0 : c->host_only;
  out->same_site =
      is_mutant("samesite-unknown") ? HTS_BL_SAMESITE_UNKNOWN : c->same_site;
  if (is_mutant("hostonly-others") && strcmp(c->name, "sid") != 0)
    out->host_only = 0;
  if (is_mutant("expires-session-zero") && c->expires < 0 &&
      strcmp(c->name, "sid") != 0)
    out->expires = 0;
  if (is_mutant("expires-hour") && c->expires >= 0)
    out->expires = c->expires + 3600;
  if (is_mutant("samesite-swap") && c->same_site == HTS_BL_SAMESITE_STRICT)
    out->same_site = HTS_BL_SAMESITE_LAX;
  if (is_mutant("samesite-strict"))
    out->same_site = HTS_BL_SAMESITE_STRICT;
  if (is_mutant("domain-others") && strcmp(c->name, "persist") == 0)
    out->domain = "evil.example";
  if (is_mutant("flags-flip") && strcmp(c->name, "persist") == 0) {
    out->http_only = !c->http_only;
    out->secure = !c->secure;
  }
  if (is_mutant("cookie-value") && strcmp(c->name, "strict") == 0)
    out->value = "tampered";
  if (is_mutant("cookie-size"))
    out->size = (uint32_t) HTS_BL_COOKIE_SIZE_1 - 4;
  if (is_mutant("cookie-reserved"))
    out->reserved = 7;
  if (is_mutant("cookie-path") && strcmp(c->name, "jsvisible") == 0)
    out->path = "/elsewhere";
}

/* WEBVIEW2_BROWSER_EXECUTABLE_FOLDER names a folder holding the runtime, and
   QTWEBENGINEPROCESS_PATH the helper program itself. */
static int runtime_absent(void) {
  const char *folder = getenv("WEBVIEW2_BROWSER_EXECUTABLE_FOLDER");
  const char *exe = getenv("QTWEBENGINEPROCESS_PATH");
  char path[1100];
  struct stat st;

  if (cfg.force_absent && !is_mutant("force-absent-ignored"))
    return 1;
  if (is_mutant("absent-available-ok") && in_available)
    return 0;
  if (is_mutant("runtime-env-ignored"))
    return 0;
  if (is_mutant("runtime-dir-exists-only"))
    return folder != NULL && stat(folder, &st) != 0;
  if (folder != NULL) {
    snprintf(path, sizeof(path), "%s/blfake-runtime", folder);
    if (access(path, R_OK) != 0)
      return 1;
  }
  return exe != NULL && access(exe, R_OK) != 0;
}

static session *find_session(hts_browser_login_id id) {
  size_t i;

  for (i = 0; i < live_count; i++)
    if (live[i]->id == id && !live[i]->finished)
      return live[i];
  return NULL;
}

static void session_free(session *s) {
  size_t i;

  for (i = 0; i < s->site_count; i++)
    freet(s->sites[i]);
  freet(s->sites);
  freet(s->url);
  freet(s->profile_name);
  freet(s->post);
  freet(s);
}

static void deliver_open(session *s);

static void deliver_cookies(session *s, const ck *copy, size_t n) {
  size_t i;

  if (s->harvest_dropped)
    return;
  if (is_mutant("extra-cookie") && n > 0 && s->req.on_cookie != NULL) {
    hts_browser_login_cookie c;
    char dom[300];

    to_api(&copy[0], &c, dom, sizeof(dom));
    c.name = "bogus";
    cb_depth++;
    s->req.on_cookie(s->req.ctx, &c);
    cb_depth--;
  }
  for (i = 0; i < n && s->req.on_cookie != NULL; i++) {
    hts_browser_login_cookie c;
    char dom[300];
    int32_t more;
    int k, times = is_mutant("cookie-flood") ? 80 : 1;

    to_api(&copy[i], &c, dom, sizeof(dom));
    cb_depth++;
    for (k = 0, more = 1; k < times && more; k++)
      more = s->req.on_cookie(s->req.ctx, &c);
    cb_depth--;
    if (!more && !is_mutant("cookie-budget-ignored") &&
        !(is_mutant("cookie-budget-first-only") && i > 0))
      break;
  }
}

static void end_session(session *s, int32_t result) {
  ck *copy = NULL;
  size_t n = 0, i;
  int harvest = result == HTS_BL_RESULT_DONE_BUTTON ||
                result == HTS_BL_RESULT_DONE_WINDOW ||
                result == HTS_BL_RESULT_DONE_HOST;
  char size[32];
  const char *ua = cfg.borrowed_ua != NULL  ? cfg.borrowed_ua
                   : cfg.user_agent != NULL ? cfg.user_agent
                                            : "blfake/1";
  int pages = !is_mutant("pages-only-done-button") ||
              result == HTS_BL_RESULT_DONE_BUTTON;

  if (s->ending)
    return;
  in_end++;
  if (is_mutant("result-none") && result == HTS_BL_RESULT_DISCARDED)
    result = HTS_BL_RESULT_NONE;
  if (is_mutant("host-close-no-harvest") && result == HTS_BL_RESULT_DONE_HOST)
    harvest = 0;
  s->ending = 1;
  s->result = result;
  ended[ended_next % 64].id = s->id;
  ended[ended_next++ % 64].result = result;
  if ((result == HTS_BL_RESULT_DISCARDED &&
       is_mutant("discard-delivers-cookies")) ||
      (result == HTS_BL_RESULT_BROWSER_GONE &&
       is_mutant("gone-delivers-cookies")))
    harvest = 1;
  if (s->child > 0) {
    kill(s->child, SIGKILL);
    waitpid(s->child, NULL, 0);
    s->child = 0;
  }
  /* Collect first, so nothing a callback does reaches this harvest. */
  if (harvest) {
    copy = calloct(s->prof->count + 1, sizeof(*copy));
    for (i = 0; copy != NULL && i < s->prof->count; i++)
      if ((alive(&s->prof->jar[i]) || is_mutant("harvest-expired")) &&
          !(is_mutant("partial-harvest") &&
            result != HTS_BL_RESULT_DONE_BUTTON &&
            strcmp(s->prof->jar[i].name, "sid") != 0)) {
        copy[n] = s->prof->jar[i];
        copy[n].name = dupe(copy[n].name);
        copy[n].value = dupe(copy[n].value);
        copy[n].domain = dupe(copy[n].domain);
        copy[n].path = dupe(copy[n].path);
        n++;
      }
  }
  if (!is_mutant("no-close-trace-gone") || result != HTS_BL_RESULT_BROWSER_GONE)
    trace(s->id, HTS_BL_EV_CLOSE, s->final_url, result, NULL);
  if (is_mutant("end-order"))
    deliver_cookies(s, copy, n);
  for (i = 0; pages && i < s->site_count && s->req.on_page != NULL; i++) {
    size_t k = is_mutant("page-reversed") ? s->site_count - 1 - i : i;
    int32_t more;

    cb_depth++;
    more = s->req.on_page(s->req.ctx, s->sites[k]);
    if (is_mutant("page-twice"))
      s->req.on_page(s->req.ctx, s->sites[k]);
    cb_depth--;
    if (!more && !is_mutant("page-budget-ignored") &&
        !(is_mutant("page-budget-first-only") && k > 0))
      break;
  }
  if (s->req.on_info != NULL &&
      !(is_mutant("info-only-done") && result != HTS_BL_RESULT_DONE_BUTTON)) {
    int req_size = s->req.width > 0 && !is_mutant("req-size-ignored");
    int32_t w = cfg.width > 0 ? cfg.width : req_size ? s->req.width : 1024;
    int32_t h = cfg.height > 0 ? cfg.height : req_size ? s->req.height : 768;

    if (is_mutant("winsize-ignored")) {
      w = 1024;
      h = 768;
    }
    snprintf(size, sizeof(size), "%dx%d", (int) w, (int) h);
    cb_depth++;
    s->req.on_info(s->req.ctx, "user-agent",
                   is_mutant("info-ua") ? "blfake/1" : ua);
    if (!(is_mutant("final-url-omitted-when-empty") && s->final_url[0] == '\0'))
      s->req.on_info(s->req.ctx, "final-url",
                     is_mutant("final-url-first") ||
                             (is_mutant("final-url-first-unless-done") &&
                              result != HTS_BL_RESULT_DONE_BUTTON &&
                              s->req.url != NULL)
                         ? s->req.url
                     : is_mutant("final-url-empty") ||
                             (is_mutant("final-url-only-done-button") &&
                              result != HTS_BL_RESULT_DONE_BUTTON)
                         ? ""
                         : s->final_url);
    if (is_mutant("spurious-tls-error"))
      s->req.on_info(s->req.ctx, "tls-error", "localhost");
    s->req.on_info(s->req.ctx, "window-size", size);
    cb_depth--;
  }
  for (i = 0; i < live_count && is_mutant("end-pumps-others"); i++)
    if (live[i] != s && !live[i]->ending && !live[i]->opened)
      deliver_open(live[i]);
  if (!is_mutant("end-order"))
    deliver_cookies(s, copy, n);
  for (i = 0; i < n; i++)
    ck_free(&copy[i]);
  freet(copy);
  if (is_mutant("memory-transient-file") && s->prof->memory &&
      getenv("XDG_RUNTIME_DIR") != NULL) {
    char d[1024];

    snprintf(d, sizeof(d), "%s/blfake-transient", getenv("XDG_RUNTIME_DIR"));
    rmtree(d);
  }
  s->finished = 1;
  cb_depth++;
  if (s->req.on_finished != NULL)
    s->req.on_finished(s->req.ctx,
                       is_mutant("finished-wrong-id") ? s->id + 1000 : s->id,
                       result);
  if (is_mutant("trace-after-finished"))
    trace(s->id, HTS_BL_EV_NAV_DONE, s->final_url, 200, NULL);
  if (is_mutant("double-finish") ||
      (is_mutant("double-finish-discard") && result == HTS_BL_RESULT_DISCARDED))
    s->req.on_finished(s->req.ctx, s->id, result);
  if (is_mutant("trace-late-far")) {
    late_trace_id = s->id;
    late_trace_wait = 200;
  }
  if (is_mutant("double-finish-late")) {
    late_fin_fn = s->req.on_finished;
    late_fin_ctx = s->req.ctx;
    late_fin_result = result;
    late_fin_id = s->id;
  }
  if (is_mutant("info-after-finish") && s->req.on_info != NULL)
    s->req.on_info(s->req.ctx, "user-agent", ua);
  if (strncmp(mutant, "r7-ctx-reuse-", 13) == 0 && r7_state == 0 &&
      s->req.on_info != NULL && s->req.on_page != NULL &&
      s->req.on_cookie != NULL) {
    r7_req = s->req;
    r7_id = s->id;
    snprintf(r7_ua, sizeof(r7_ua), "%s", ua);
    snprintf(r7_site, sizeof(r7_site), "%s",
             s->site_count > 0 ? s->sites[0] : "http://localhost");
    r7_state = 1;
  }
  cb_depth--;
  in_end--;
}

static void *gone_thread(void *arg) {
  end_session(arg, HTS_BL_RESULT_BROWSER_GONE);
  return NULL;
}

static void add_site(session *s, const bl_url *u) {
  char site[400];
  size_t i;
  char **grown;

  if ((is_mutant("page-first-only") && s->site_count > 0) ||
      is_mutant("no-pages"))
    return;
  bl_url_site(u, site, sizeof(site));
  if (is_mutant("page-extra") && s->site_count == 0 &&
      (grown = realloct(s->sites, sizeof(*grown))) != NULL) {
    s->sites = grown;
    s->sites[s->site_count++] = strdupt("http://never-answered.invalid:80");
  }
  for (i = 0; i < s->site_count; i++)
    if (strcmp(s->sites[i], site) == 0)
      return;
  grown = realloct(s->sites, (s->site_count + 1) * sizeof(*grown));
  if (grown == NULL)
    return;
  s->sites = grown;
  s->sites[s->site_count++] = strdupt(site);
}

/* Copies the text between NEEDLE in TEXT and the next double quote. Returns 1
   when it found one that fits, else leaves OUT empty. */
static int copy_quoted(const char *text, const char *needle, char *out,
                       size_t size) {
  const char *p, *e;

  out[0] = '\0';
  if (text == NULL || (p = strstr(text, needle)) == NULL)
    return 0;
  p += strlen(needle);
  if ((e = strchr(p, '"')) == NULL || (size_t) (e - p) >= size)
    return 0;
  memcpy(out, p, (size_t) (e - p));
  out[e - p] = '\0';
  return 1;
}

/* Copies the value="..." of the input named NAME in BODY. */
static void form_field(const char *body, const char *name, char *out,
                       size_t size) {
  char needle[128];

  snprintf(needle, sizeof(needle), "name=\"%s\" value=\"", name);
  copy_quoted(body, needle, out, size);
}

/* The value the automation script types into element ID. */
static void script_value(const char *id, char *out, size_t size) {
  char needle[128];

  snprintf(needle, sizeof(needle), "getElementById(\"%s\").value = \"", id);
  copy_quoted(cfg.automation, needle, out, size);
}

/* Is BODY a login form the automation script submits? */
static int automation_applies(const bl_url *u, const char *body) {
  return cfg.automation != NULL && strncmp(u->path, "/login", 6) == 0 &&
         strstr(body, "<form id=\"login\"") != NULL &&
         strstr(body, "LOGIN-FAILED") == NULL;
}

/* The POST body of the login form in BODY, filled by the automation script,
   or NULL. */
static char *automation_post(const char *body) {
  char next[512], scenario[256], user[64], pass[64];
  size_t len;
  char *post;

  form_field(body, "next", next, sizeof(next));
  form_field(body, "scenario", scenario, sizeof(scenario));
  script_value("user", user, sizeof(user));
  script_value("pass", pass, sizeof(pass));
  len = strlen(next) + strlen(scenario) + strlen(user) + strlen(pass) + 64;
  if ((post = malloct(len)) != NULL)
    /* The fields hold no character a form would escape. */
    snprintf(post, len, "next=%s&scenario=%s&user=%s&pass=%s", next, scenario,
             user, pass);
  return post;
}

/* Appends the User-Agent and Accept-Language lines a browser sends. */
static void browser_headers(char *extra, size_t size) {
  size_t len = strlen(extra);
  const char *ua = cfg.user_agent != NULL && !is_mutant("ua-ignored")
                       ? cfg.user_agent
                       : "blfake/1";

  snprintf(extra + len, size - len, "User-Agent: %s\r\n", ua);
  len = strlen(extra);
  if (cfg.accept_language != NULL && !is_mutant("lang-ignored"))
    snprintf(extra + len, size - len, "Accept-Language: %s\r\n",
             cfg.accept_language);
}

/* Fetches PATH relative to page U, as a fetch() in its script does. Returns 0
   when PATH does not resolve. */
static int script_fetch(session *s, const bl_url *u, const char *path) {
  char cookies[4096];
  bl_url r;
  bl_resp resp;

  if (!bl_url_resolve(u, path, &r))
    return 0;
  cookie_header(s->prof, &r, cookies, sizeof(cookies) - 512);
  browser_headers(cookies, sizeof(cookies));
  if (bl_http("GET", &r, cookies, NULL, &resp))
    bl_resp_free(&resp);
  return 1;
}

/* The server's storage page: sets then reads localStorage, then reports.
   Returns 1 when it set a marker, so the page goes on to /storage/saved. */
static int storage_page(session *s, const bl_url *u, const char *body) {
  const char *m = strstr(body, "var marker = ");
  char marker[64] = "", report[512];

  if (m == NULL)
    return 0;
  m += strlen("var marker = ");
  if (*m == '"' && sscanf(m + 1, "%63[0-9a-f]", marker) == 1) {
    freet(s->prof->marker);
    s->prof->marker = strdupt(marker);
    save(s->prof);
  }
  snprintf(report, sizeof(report), "/storage/report?status=%s&local=%s&idb=%s",
           s->prof->marker != NULL ? "PRESENT" : "EMPTY",
           s->prof->marker != NULL ? s->prof->marker : "",
           s->prof->marker != NULL ? s->prof->marker : "");
  return script_fetch(s, u, report) && marker[0] != '\0';
}

/* Copies the string of `var NAME = "...";` in BODY. Returns 1 when found. */
static int js_var(const char *body, const char *name, char *out, size_t size) {
  char needle[64];

  snprintf(needle, sizeof(needle), "var %s = \"", name);
  return copy_quoted(body, needle, out, size);
}

/* Loads URL in a popup window that page OPENER opened, on the session's
   profile. Copies the token it posts to its opener, and returns 1 when it
   calls window.close(). */
static int popup_load(session *s, const bl_url *opener, const char *kind,
                      const char *url, char *token, size_t size) {
  char extra[8192], value[4096], text[2200], other[2200], loc[2048];
  int https = strcmp(kind, "https") == 0;
  int js = strcmp(kind, "javascript") == 0;
  bl_url u, next;
  bl_resp resp;
  int i, closes, prefixed, home, hops = 0;

  token[0] = '\0';
  if (!bl_url_parse(url, &u))
    return 0;
  bl_url_format(&u, text, sizeof(text));
  if (is_mutant("popup-nav-trace") || (js && is_mutant("popup-js-nav-trace")))
    trace(s->id, HTS_BL_EV_NAV_START, text, 0, NULL);
  if (is_mutant("popup-extra-open"))
    trace(s->id, HTS_BL_EV_OPEN, text, 0, NULL);
  if (is_mutant("popup-trace-blank"))
    trace(s->id, HTS_BL_EV_NAV_START, "about:blank", 0, NULL);
  if (is_mutant("popup-trace-new-id"))
    trace(s->id + 100000, HTS_BL_EV_NAV_START, "about:blank", 0, NULL);
  if (is_mutant("popup-trace-id0"))
    trace(0, HTS_BL_EV_NAV_START, text, 0, NULL);
  if (is_mutant("r4-open-new-id")) {
    trace(s->id + 100000, HTS_BL_EV_OPEN, text, 0, NULL);
    trace(s->id + 100000, HTS_BL_EV_CLOSE, text, 0, NULL);
  }
  if (is_mutant("r4-open-id0"))
    trace(0, HTS_BL_EV_OPEN, text, 0, NULL);
  if (is_mutant("r5-blank-url-id0")) {
    bl_url_format(opener, other, sizeof(other));
    trace(0, HTS_BL_EV_NAV_START, other, 0, NULL);
  }
  if (is_mutant("popup-trace-opener")) {
    bl_url_format(opener, other, sizeof(other));
    trace(s->id, HTS_BL_EV_NAV_START, other, 0, NULL);
  }
  if (is_mutant("popup-trace-main-path")) {
    bl_url main = u;

    snprintf(main.path, sizeof(main.path), "/popup");
    bl_url_format(&main, other, sizeof(other));
    trace(s->id, HTS_BL_EV_NAV_START, other, 0, NULL);
  }
  if (is_mutant("popup-final-url") ||
      (https && is_mutant("popup-final-url-https")))
    snprintf(s->final_url, sizeof(s->final_url), "%s", text);
  for (;;) {
    extra[0] = '\0';
    if (!is_mutant("popup-no-cookies"))
      cookie_header(s->prof, &u, extra, sizeof(extra) - 512);
    browser_headers(extra, sizeof(extra));
    if (!bl_http("GET", &u, extra, NULL, &resp))
      return 0;
    if (!is_mutant("popup-no-pages") &&
        !(js && is_mutant("popup-js-no-pages")) &&
        !is_mutant("r6-pages-on-close") &&
        !(resp.status >= 300 && resp.status < 400 &&
          is_mutant("r7-popup-no-redirect-site")))
      add_site(s, &u);
    for (i = 0; !is_mutant("popup-own-jar") &&
                !(https && is_mutant("popup-own-jar-https")) &&
                bl_header(resp.headers, "Set-Cookie", i, value, sizeof(value));
         i++) {
      set_cookie(s, s->prof, is_mutant("popup-cookie-host") ? opener : &u,
                 value);
      if (is_mutant("popup-cookie-both"))
        set_cookie(s, s->prof, opener, value);
    }
    if (resp.status < 300 || resp.status >= 400 || hops++ >= 5 ||
        !bl_header(resp.headers, "Location", 0, loc, sizeof(loc)) ||
        !bl_url_resolve(&u, loc, &next))
      break;
    bl_resp_free(&resp);
    u = next;
  }
  bl_url_format(&u, text, sizeof(text));
  /* Is the popup on its opener's host, as msal's redirect page is? */
  home = strcmp(u.host, opener->host) == 0 && u.port == opener->port;
  if (home && is_mutant("popup-trace-same-host"))
    trace(s->id, HTS_BL_EV_NAV_START, text, 0, NULL);
  prefixed = cfg.done_prefix != NULL &&
             strncmp(text, cfg.done_prefix, strlen(cfg.done_prefix)) == 0;
  if (prefixed && home && hops == 0 && is_mutant("r4-done-prefix-direct"))
    snprintf(s->final_url, sizeof(s->final_url), "%s", text);
  if (prefixed &&
      (is_mutant("popup-done-prefix") ||
       (https && is_mutant("popup-done-prefix-https")) ||
       (https && hops > 0 && is_mutant("r5-https-redirect")) ||
       (https && home && hops == 0 && is_mutant("r5-https-direct")) ||
       (home && is_mutant("popup-done-prefix-same-host")) ||
       (home && hops == 0 && is_mutant("r4-done-prefix-direct")))) {
    bl_resp_free(&resp);
    end_session(s, HTS_BL_RESULT_DONE_BUTTON);
    return 0;
  }
  if (prefixed && is_mutant("popup-done-prefix-late"))
    s->popup_done = 1;
  if (prefixed &&
      (is_mutant("r6-late-done") || is_mutant("r8-late-done-slow") ||
       is_mutant("r8-self-done-host"))) {
    deadline_in(&s->late_done, is_mutant("r6-late-done") ? 700 : 2500);
    s->late_result = is_mutant("r8-self-done-host") ? HTS_BL_RESULT_DONE_HOST
                                                    : HTS_BL_RESULT_DONE_BUTTON;
  }
  if (((is_mutant("popup-automation") ||
        (https && is_mutant("popup-automation-https"))) &&
       automation_applies(&u, resp.body)) ||
      (home && is_mutant("r4-automation-home") && cfg.automation != NULL &&
       strstr(resp.body, "<form id=\"login\"") != NULL) ||
      (home && is_mutant("r5-automation-home-path") &&
       automation_applies(&u, resp.body))) {
    char *post = automation_post(resp.body);
    bl_url login;
    bl_resp posted;

    if (post != NULL && bl_url_resolve(&u, "/login", &login) &&
        bl_http("POST", &login, extra, post, &posted))
      bl_resp_free(&posted);
    freet(post);
  }
  if (strstr(resp.body, "opener.postMessage") != NULL &&
      !is_mutant("popup-ignores-message"))
    js_var(resp.body, "token", token, size);
  closes = strstr(resp.body, "window.close()") != NULL ||
           (home && is_mutant("r5-close-on-home"));
  if (!closes && strstr(resp.body, "/popup/alive") != NULL &&
      bl_url_resolve(&u, "/popup/alive", &beat.url)) {
    beat.owner = s->id;
    beat.blank = !https;
    clock_gettime(CLOCK_MONOTONIC, &beat.last);
  }
  if (closes && is_mutant("r6-pages-on-close"))
    add_site(s, &u);
  if (closes && is_mutant("popup-extra-close"))
    trace(s->id, HTS_BL_EV_CLOSE, text, 0, NULL);
  if (closes && is_mutant("popup-close-final-url"))
    snprintf(s->final_url, sizeof(s->final_url), "%s", text);
  bl_resp_free(&resp);
  return closes;
}

/* The server's popup sign-in page. A blank or https popup loads its sign-in
   page, and a data:, blob: or javascript: popup loads nothing. Unless the
   page stays, it then redeems the token the popup posted, or gives up.
   Returns 1 when it handled the page. */
static int popup_page(session *s, const bl_url *u, const char *body) {
  char kind[16], then[1024], leak[1024], fallback[256], stay[4], watch[4];
  char got[64];
  char next[400], token[64] = "";
  const char *first = NULL;

  if (!js_var(body, "kind", kind, sizeof(kind)) ||
      !js_var(body, "then", then, sizeof(then)) ||
      !js_var(body, "leak", leak, sizeof(leak)) ||
      !js_var(body, "stay", stay, sizeof(stay)) ||
      !js_var(body, "watch", watch, sizeof(watch)) ||
      !js_var(body, "fallback", fallback, sizeof(fallback)))
    return 0;
  if (strcmp(kind, "blank") != 0 && strcmp(kind, "https") != 0 &&
      is_mutant("r5-refused-id0")) {
    snprintf(got, sizeof(got), "%s:", kind);
    trace(0, HTS_BL_EV_NAV_START, got, 0, NULL);
  }
  if (is_mutant("popup-same-window")) {
    int opens = strcmp(kind, "blank") == 0 || strcmp(kind, "https") == 0;

    if (bl_url_resolve(u, opens ? then : leak, &s->nav))
      s->nav_pending = 1;
    return 1;
  }
  if (strcmp(kind, "blank") == 0) {
    if (!is_mutant("popup-never-opens"))
      first = then;
  } else if (strcmp(kind, "https") == 0) {
    if (!is_mutant("popup-refuses-https"))
      first = then;
  } else if ((strcmp(kind, "data") == 0 && is_mutant("popup-loads-data")) ||
             (strcmp(kind, "blob") == 0 && is_mutant("popup-loads-blob")) ||
             (strcmp(kind, "javascript") == 0 &&
              (is_mutant("popup-runs-javascript") ||
               is_mutant("popup-js-nav-trace") ||
               is_mutant("popup-js-no-pages")))) {
    /* The popup's script loads LEAK, and a data: or blob: one posts first. */
    first = leak;
    if (strcmp(kind, "javascript") != 0)
      js_var(body, "token", token, sizeof(token));
  } else if (strcmp(kind, "data") == 0 && is_mutant("popup-data-posts")) {
    /* The script runs, but its load is blocked. */
    js_var(body, "token", token, sizeof(token));
  }
  if (first != NULL) {
    int closes = popup_load(s, u, kind, first, got, sizeof(got));

    if (s->ending)
      return 1;
    if (token[0] == '\0')
      snprintf(token, sizeof(token), "%s", got);
    if (closes && (is_mutant("popup-close-ends") ||
                   (stay[0] == '1' && is_mutant("popup-close-ends-stay")))) {
      end_session(s, HTS_BL_RESULT_DONE_WINDOW);
      return 1;
    }
    /* The opener sees w.closed and tells the server. */
    if (closes && watch[0] == '1' && !is_mutant("popup-close-ignored"))
      script_fetch(s, u, "/popup/closed");
    if (!closes && watch[0] == '1' &&
        is_mutant(strcmp(kind, "blank") == 0 ? "r8-blank-late-close"
                                             : "r7-late-close")) {
      deadline_in(&s->late_close, 3000);
      s->late_close_page = *u;
    }
  }
  if (strcmp(stay, "1") == 0)
    return 1;
  if (token[0] != '\0')
    snprintf(next, sizeof(next), "/popup/redeem?token=%s", token);
  else
    snprintf(next, sizeof(next), "%s", fallback);
  if (bl_url_resolve(u, next, &s->nav))
    s->nav_pending = 1;
  return 1;
}

static void nav_step(session *s) {
  char url_text[2200], extra[8192], value[4096], loc[2048];
  bl_url u = s->nav;
  bl_resp resp;
  char *post = s->post;
  int ok, i;

  s->post = NULL;
  bl_url_format(&u, url_text, sizeof(url_text));
  trace(s->id, HTS_BL_EV_NAV_START, url_text, 0, NULL);
  cookie_header(s->prof, &u, extra, sizeof(extra) - 512);
  browser_headers(extra, sizeof(extra));
  ok = bl_http(post != NULL ? "POST" : "GET", &u, extra, post, &resp);
  freet(post);
  snprintf(s->final_url, sizeof(s->final_url), "%s", url_text);
  if (!ok) {
    trace(s->id, HTS_BL_EV_NAV_DONE, url_text, -1, NULL);
    s->nav_pending = 0;
    return;
  }
  add_site(s, &u);
  for (i = 0; bl_header(resp.headers, "Set-Cookie", i, value, sizeof(value));
       i++)
    set_cookie(s, s->prof, &u, value);
  trace(s->id, HTS_BL_EV_NAV_DONE, url_text, resp.status, NULL);
  if (resp.status >= 300 && resp.status < 400 &&
      bl_header(resp.headers, "Location", 0, loc, sizeof(loc)) &&
      s->redirects++ < 20 && bl_url_resolve(&u, loc, &s->nav)) {
    bl_resp_free(&resp);
    return;
  }
  s->nav_pending = 0;
  s->redirects = 0;
  if (strncmp(u.path, "/storage", 8) == 0 &&
      strncmp(u.path, "/storage/", 9) != 0 && storage_page(s, &u, resp.body) &&
      bl_url_resolve(&u, "/storage/saved", &s->nav)) {
    bl_resp_free(&resp);
    s->nav_pending = 1;
    return;
  }
  if (cfg.done_prefix != NULL &&
      (is_mutant("done-prefix-exact")
           ? strcmp(url_text, cfg.done_prefix) == 0
           : strncmp(url_text, cfg.done_prefix, strlen(cfg.done_prefix)) ==
                 0)) {
    bl_resp_free(&resp);
    end_session(s, is_mutant("done-as-host") ? HTS_BL_RESULT_DONE_HOST
                                             : HTS_BL_RESULT_DONE_BUTTON);
    return;
  }
  if (strncmp(u.path, "/popup?", 7) == 0 && popup_page(s, &u, resp.body)) {
    bl_resp_free(&resp);
    return;
  }
  if (strstr(resp.body, "window.close()") != NULL) {
    bl_resp_free(&resp);
    end_session(s, is_mutant("window-as-done") ? HTS_BL_RESULT_DONE_BUTTON
                                               : HTS_BL_RESULT_DONE_WINDOW);
    return;
  }
  if (s->submits < 8 && automation_applies(&u, resp.body)) {
    s->post = automation_post(resp.body);
    s->submits++;
    if (s->post != NULL && bl_url_resolve(&u, "/login", &s->nav))
      s->nav_pending = 1;
  }
  bl_resp_free(&resp);
}

static void deliver_open(session *s) {
  s->opened = 1;
  trace(s->id, HTS_BL_EV_OPEN, s->url, 0, NULL);
  if (is_mutant("info-before-open") && s->req.on_info != NULL) {
    cb_depth++;
    s->req.on_info(s->req.ctx, "tls-error", "early");
    cb_depth--;
  }
  if (s->req.on_open != NULL) {
    cb_depth++;
    in_on_open++;
    s->req.on_open(s->req.ctx, s->id);
    if (is_mutant("trace-ended-at-open") && s->id == 10)
      trace(1, HTS_BL_EV_NAV_DONE, "http://localhost/", 200, NULL);
    if (r7_state == 1 && s->id != r7_id) {
      hts_browser_login_cookie c;

      r7_state = 2;
      memset(&c, 0, sizeof(c));
      c.size = sizeof(c);
      c.name = "SID";
      c.value = "1";
      c.domain = "localhost";
      c.path = "/";
      if (is_mutant("r7-ctx-reuse-info"))
        r7_req.on_info(r7_req.ctx, "user-agent", r7_ua);
      else if (is_mutant("r7-ctx-reuse-page"))
        (void) r7_req.on_page(r7_req.ctx, r7_site);
      else
        (void) r7_req.on_cookie(r7_req.ctx, &c);
    }
    in_on_open--;
    cb_depth--;
  }
}

static void sweep(void) {
  size_t i = 0;

  while (i < live_count)
    if (live[i]->finished) {
      session_free(live[i]);
      live[i] = live[--live_count];
    } else {
      i++;
    }
}

static void enqueue(hts_browser_login_id id, int32_t mode) {
  pthread_mutex_lock(&q_lock);
  if (queue_len < sizeof(queue) / sizeof(queue[0])) {
    queue[queue_len].id = id;
    queue[queue_len++].mode = mode;
  }
  pthread_mutex_unlock(&q_lock);
}

static hts_browser_login_request late_rq;
static int late_rq_armed;

/* Mutants call back a refused open() or run(), inline or at the next pump. */
static void refused_calls_back(const hts_browser_login_request *req) {
  if (is_mutant("refused-open-traces"))
    trace(0, HTS_BL_EV_OPEN, NULL, 0, NULL);
  if (req == NULL)
    return;
  if (is_mutant("r5-refused-onopen") && req->on_open != NULL)
    req->on_open(req->ctx, 0);
  if (is_mutant("r5-refused-info") && req->on_info != NULL)
    req->on_info(req->ctx, "user-agent", "blfake/1");
  if ((is_mutant("r5-refused-cookie-late") && req->on_cookie != NULL) ||
      (is_mutant("r5-refused-help-late") && req->on_help != NULL)) {
    late_rq = *req;
    late_rq_armed = 1;
  }
}

/* One turn of the "host loop". */
/* Polls the popup's heartbeat every 200 ms while its session lives. */
static void heartbeat(void) {
  session *s = beat.owner != 0 ? find_session(beat.owner) : NULL;
  int gone = s == NULL || s->ending;
  /* r7 slows the https popup's beat, and r8 the blank one's. */
  int slow =
      is_mutant(beat.blank ? "r8-blank-slow-outlive" : "r7-slow-outlive");
  struct timespec now;
  bl_resp resp;

  if (beat.owner == 0)
    return;
  if (gone && !is_mutant("r5-popup-outlives") && !slow) {
    beat.owner = 0;
    return;
  }
  clock_gettime(CLOCK_MONOTONIC, &now);
  /* The slow-outlive mutants beat at 1 Hz, as a throttled background tab. */
  if ((now.tv_sec - beat.last.tv_sec) * 1000 +
          (now.tv_nsec - beat.last.tv_nsec) / 1000000 <
      (gone && slow ? 1000 : 200))
    return;
  beat.last = now;
  if (bl_http("GET", &beat.url, "", NULL, &resp))
    bl_resp_free(&resp);
}

static void pump_once(void) {
  size_t i, n, pending;
  int busy = 0;

  pthread_mutex_lock(&big_lock);
  if (late_trace_id != 0 && --late_trace_wait <= 0) {
    hts_browser_login_id id = late_trace_id;

    late_trace_id = 0;
    trace(id, HTS_BL_EV_NAV_DONE, "https://localhost/", 200, NULL);
  }
  if (late_rq_armed) {
    hts_browser_login_cookie c;

    late_rq_armed = 0;
    memset(&c, 0, sizeof(c));
    c.size = sizeof(c);
    c.name = "sid";
    c.value = "v";
    c.domain = "localhost";
    c.path = "/";
    cb_depth++;
    if (is_mutant("r5-refused-cookie-late"))
      (void) late_rq.on_cookie(late_rq.ctx, &c);
    else
      late_rq.on_help(late_rq.ctx, 0);
    cb_depth--;
  }
  if (late_fin_fn != NULL) {
    hts_browser_login_finished_fn f = late_fin_fn;

    late_fin_fn = NULL;
    cb_depth++;
    f(late_fin_ctx, late_fin_id, late_fin_result);
    cb_depth--;
  }
  if (late_fn != NULL) {
    hts_browser_login_cookie c;
    char dom[300];

    to_api(&late_ck, &c, dom, sizeof(dom));
    cb_depth++;
    late_fn(late_ctx, &c);
    cb_depth--;
    late_fn = NULL;
    ck_free(&late_ck);
  }
  for (i = 0; i < live_count; i++)
    if (live[i]->host_url != NULL) {
      if (bl_url_parse(live[i]->host_url, &live[i]->nav))
        live[i]->nav_pending = 1;
      live[i]->host_url = NULL;
    }
  pthread_mutex_lock(&q_lock);
  pending = queue_len;
  pthread_mutex_unlock(&q_lock);
  while (pending-- > 0) {
    hts_browser_login_id id;
    int32_t mode;
    session *s;

    pthread_mutex_lock(&q_lock);
    id = queue[0].id;
    mode = queue[0].mode;
    memmove(queue, queue + 1, --queue_len * sizeof(queue[0]));
    pthread_mutex_unlock(&q_lock);
    s = find_session(id);
    if (s == NULL || s->ending)
      continue;
    if (!s->opened) {
      /* A close waits for on_open, the session's first callback. */
      deliver_open(s);
      if (!is_mutant("early-close-lost"))
        enqueue(id, mode);
    } else {
      int harvest = mode == HTS_BL_CLOSE_HARVEST;
      int known = harvest || mode == HTS_BL_CLOSE_DISCARD;

      if (is_mutant("harvest-as-discard"))
        harvest = 0;
      else if (is_mutant("discard-as-host"))
        harvest = 1;
      if (!known && is_mutant("close-unknown-harvests"))
        harvest = known = 1;
      if (!known && is_mutant("close-unknown-discards"))
        known = 1;
      end_session(s, !known    ? HTS_BL_RESULT_BAD_REQUEST
                     : harvest ? (s->popup_done ? HTS_BL_RESULT_DONE_BUTTON
                                                : HTS_BL_RESULT_DONE_HOST)
                               : HTS_BL_RESULT_DISCARDED);
    }
    busy = 1;
  }
  heartbeat();
  n = live_count;
  for (i = 0; i < n && i < live_count; i++) {
    session *s = live[i];

    if (s->finished || s->ending)
      continue;
    if (deadline_passed(&s->late_done)) {
      end_session(s, s->late_result);
      busy = 1;
      continue;
    }
    if (deadline_passed(&s->late_close)) {
      s->late_close.tv_sec = 0;
      script_fetch(s, &s->late_close_page, "/popup/closed");
      busy = 1;
    }
    if (!s->opened) {
      if (pumping == 0 && is_mutant("open-needs-run"))
        continue;
      deliver_open(s);
      busy = 1;
    } else if (s->child > 0 && waitpid(s->child, NULL, WNOHANG) == s->child) {
      s->child = 0;
      if (is_mutant("gone-thread")) {
        pthread_t t;

        if (pthread_create(&t, NULL, gone_thread, s) == 0)
          pthread_join(t, NULL);
      } else {
        end_session(s, is_mutant("gone-as-discard")
                           ? HTS_BL_RESULT_DISCARDED
                           : HTS_BL_RESULT_BROWSER_GONE);
      }
      busy = 1;
    } else if (s->crash_pending) {
      s->crash_pending = 0;
      s->nav_pending = 0;
      if (is_mutant("crash-ends")) {
        end_session(s, HTS_BL_RESULT_BROWSER_GONE);
        continue;
      }
      if (!is_mutant("crash-no-trace"))
        trace(s->id, HTS_BL_EV_RENDERER_CRASH, NULL, 0, NULL);
      if (s->req.on_info != NULL && !is_mutant("crash-no-info")) {
        cb_depth++;
        s->req.on_info(s->req.ctx, "renderer-crash", "");
        cb_depth--;
      }
      busy = 1;
    } else if (s->nav_pending) {
      nav_step(s);
      busy = 1;
    }
  }
  sweep();
  pthread_mutex_unlock(&big_lock);
  if (!busy)
    usleep(2000);
}

static int32_t HTS_BL_CALL fake_available(char *version, size_t size) {
  int absent;

  in_available++;
  absent = runtime_absent();
  in_available--;
  if (version != NULL && size < 11 && is_mutant("available-cut-refused"))
    return 0;
  if (absent || (cb_depth > 0 && is_mutant("available-in-callback-0")) ||
      (is_mutant("available-off-thread-0") &&
       !pthread_equal(main_thread, pthread_self())))
    return 0;
  if (version != NULL && size == 0 && is_mutant("version-size0-written"))
    version[0] = '\0';
  if (version != NULL && size > 0 && is_mutant("version-empty"))
    version[0] = '\0';
  else if (version != NULL && is_mutant("version-overflow"))
    memcpy(version, "blfake 1.0", 11);
  else if (version != NULL && size > 0)
    snprintf(version, size, "blfake 1.0");
  return 1;
}

/* Mutants forget-all-memory and fresh-wipes-memory: every MEMORY jar goes. */
static void wipe_all_memory(void) {
  profile *q;

  for (q = profiles; q != NULL; q = q->next)
    if (q->memory)
      jar_clear(q);
}

static void fresh_wipe(profile *p) {
  char *keep_marker = is_mutant("fresh-keeps-storage") ? dupe(p->marker) : NULL;

  if (is_mutant("fresh-keeps-cookies")) {
    load(p);
    freet(p->marker);
  } else if (is_mutant("fresh-keeps-persist")) {
    size_t i = 0;

    load(p);
    while (i < p->count)
      if (strcmp(p->jar[i].name, "persist") != 0) {
        ck_free(&p->jar[i]);
        p->jar[i] = p->jar[--p->count];
      } else {
        i++;
      }
    freet(p->marker);
  } else {
    jar_clear(p);
    freet(p->marker);
    rmtree(p->key);
  }
  if (is_mutant("fresh-wipes-memory"))
    wipe_all_memory();
  p->marker = keep_marker;
  save(p);
}

/* Mutants call a refused call's on_finished at the next pump. */
static void post_finish(const hts_browser_login_request *req, int32_t r) {
  late_fin_fn = req->on_finished;
  late_fin_ctx = req->ctx;
  late_fin_result = r;
  late_fin_id = 0;
}

static hts_browser_login_id open_session(const hts_browser_login_request *req,
                                         int32_t *result) {
  int32_t dummy;
  session *s;
  profile *p;
  pid_t parent;

  int lax = result == NULL && is_mutant("null-result-ok");
  int32_t mode = req == NULL ? 0 : req->profile_mode;
  size_t i;

  if ((mode > HTS_BL_PROFILE_MEMORY && is_mutant("mode7-ok")) ||
      (mode < HTS_BL_PROFILE_KEEP && is_mutant("mode-neg-ok")))
    mode = HTS_BL_PROFILE_MEMORY;

  if (result == NULL)
    result = &dummy;
  *result = HTS_BL_RESULT_NONE;
  if (req == NULL ||
      (req->size < HTS_BL_REQUEST_SIZE_1 &&
       !is_mutant("bad-request-accepts-small") && !lax) ||
      (req->size != sizeof(*req) && is_mutant("request-size-exact")) ||
      (req->on_finished == NULL && !is_mutant("null-finished-ok")) ||
      (req->profile == NULL && is_mutant("null-profile-refused")) ||
      ((req->on_open == NULL || req->on_cookie == NULL) &&
       is_mutant("optional-callbacks-required")) ||
      (req->texts != NULL && is_mutant("texts-refused")) ||
      mode < HTS_BL_PROFILE_KEEP || mode > HTS_BL_PROFILE_MEMORY) {
    *result = HTS_BL_RESULT_BAD_REQUEST;
    refused_calls_back(req);
    if (req != NULL && req->on_finished != NULL &&
        is_mutant("failed-open-finishes"))
      req->on_finished(req->ctx, 0, *result);
    return 0;
  }
  if ((in_trace > 0 && in_api > 0 && !is_mutant("trace-open-ok")) ||
      (cb_depth > 0 && is_mutant("open-in-callback-refused")) ||
      (in_end > 0 && is_mutant("open-busy-in-end-callback")) ||
      (in_forget > 0 && is_mutant("open-busy-any-forget"))) {
    *result = HTS_BL_RESULT_BUSY;
    refused_calls_back(req);
    if (is_mutant("busy-calls-finished") ||
        (is_mutant("trace-busy-finishes") && in_trace > 0))
      req->on_finished(req->ctx, 0, *result);
    if (is_mutant("r4-busy-finish-late"))
      post_finish(req, *result);
    return 0;
  }
  if (req->url == NULL && is_mutant("blank-refused")) {
    *result = HTS_BL_RESULT_NO_WINDOW;
    return 0;
  }
  if (runtime_absent()) {
    *result = is_mutant("absent-nobrowser") ? HTS_BL_RESULT_NO_BROWSER
                                            : HTS_BL_RESULT_NO_RUNTIME;
    refused_calls_back(req);
    if (is_mutant("failed-open-finishes"))
      req->on_finished(req->ctx, 0, *result);
    if (is_mutant("r4-absent-finish-late"))
      post_finish(req, *result);
    return 0;
  }
  p = find_profile(req->profile, mode, 0);
  if (p != NULL && p->forgetting && !is_mutant("open-during-forget")) {
    *result = HTS_BL_RESULT_BUSY;
    refused_calls_back(req);
    if (is_mutant("r4-busy-finish-late"))
      post_finish(req, *result);
    return 0;
  }
  for (i = 0; i < live_count && (is_mutant("open-shared-profile-refused") ||
                                 (is_mutant("open-shared-keep-refused") &&
                                  mode != HTS_BL_PROFILE_MEMORY));
       i++)
    if (p != NULL && live[i]->prof == p && !live[i]->finished) {
      *result = HTS_BL_RESULT_BUSY;
      return 0;
    }
  for (i = 0; i < forgotten_count && is_mutant("open-after-forget-busy"); i++)
    if (req->profile != NULL && strcmp(forgotten[i], req->profile) == 0) {
      *result = HTS_BL_RESULT_BUSY;
      return 0;
    }
  if (live_count >= sizeof(live) / sizeof(live[0]) ||
      (s = calloct(1, sizeof(*s))) == NULL) {
    *result = HTS_BL_RESULT_NO_WINDOW;
    return 0;
  }
  in_api++;
  if (p == NULL) {
    p = find_profile(req->profile, mode, 1);
    if (p != NULL)
      trace(0, HTS_BL_EV_PROFILE_CREATED, NULL, 0, p->key);
  }
  if (p != NULL && !p->memory) {
    if (mode == HTS_BL_PROFILE_FRESH)
      fresh_wipe(p);
    else if (!is_mutant("keep-not-on-disk"))
      load(p);
  }
  in_api--;
  if (p == NULL) {
    freet(s);
    *result = HTS_BL_RESULT_NO_WINDOW;
    return 0;
  }
  s->prof = p;
  s->req = *req;
  s->req.size = sizeof(s->req);
  s->req.profile_mode = mode;
  s->url = dupe(req->url);
  s->profile_name = dupe(req->profile);
  s->req.url = s->url;
  s->req.profile = s->profile_name;
  s->req.texts = NULL;
  s->req.text_count = 0;
  s->gui = pthread_self();
  gui_thread = s->gui;
  s->id = next_id++;
  if (is_mutant("ids-reused"))
    for (s->id = 1; find_session(s->id) != NULL; s->id++)
      continue;
  if (req->url != NULL && is_mutant("request-not-copied"))
    s->host_url = req->url;
  else if (req->url != NULL && bl_url_parse(req->url, &s->nav))
    s->nav_pending = 1;
  snprintf(s->final_url, sizeof(s->final_url), "%s",
           is_mutant("final-url-about-blank") ? "about:blank"
           : req->url != NULL                 ? req->url
                                              : "");
  parent = getpid();
  s->child = is_mutant("no-child") ? 0 : fork();
  if (s->child == 0 && !is_mutant("no-child")) {
    /* Outlives no suite that died without ending its session. */
    while (getppid() == parent)
      sleep(1);
    _exit(0);
  }
  if (s->child < 0) {
    fprintf(stderr, "blfake: fork: %s\n", strerror(errno));
    session_free(s);
    *result = HTS_BL_RESULT_NO_BROWSER;
    return 0;
  }
  live[live_count++] = s;
  if (is_mutant("open-inline-callback"))
    deliver_open(s);
  return s->id;
}

static hts_browser_login_id HTS_BL_CALL
fake_open(const hts_browser_login_request *req, int32_t *result) {
  return open_session(req, result);
}

static int pumping_busy(void) {
  if (is_mutant("r4-busy-trace-open-only") && in_trace > 0 &&
      trace_ev != HTS_BL_EV_OPEN)
    return cb_depth - in_trace > 0 || pumping > 0;
  if (is_mutant("busy-not-in-trace"))
    return cb_depth - in_trace > 0 || pumping > 0;
  if (is_mutant("busy-only-on-open"))
    return in_on_open > 0 || pumping > 0;
  return cb_depth > 0 || pumping > 0;
}

static int32_t HTS_BL_CALL fake_run(const hts_browser_login_request *req) {
  int32_t result;
  hts_browser_login_id id;
  session *s;
  int busy = pumping_busy();

  if (busy && !is_mutant("run-not-busy") && !is_mutant("r5-busy-run-anyway")) {
    refused_calls_back(req);
    if (is_mutant("busy-calls-finished"))
      req->on_finished(req->ctx, 0, HTS_BL_RESULT_BUSY);
    if (is_mutant("r4-busy-finish-late"))
      post_finish(req, HTS_BL_RESULT_BUSY);
    return HTS_BL_RESULT_BUSY;
  }
  id = open_session(req, &result);
  if (id == 0)
    return is_mutant("run-refused-none") && result != HTS_BL_RESULT_BAD_REQUEST
               ? HTS_BL_RESULT_NONE
               : result;
  pumping++;
  s = find_session(id);
  if (s != NULL && !s->opened)
    deliver_open(s);
  for (;;) {
    size_t i;
    int found = 0;

    pthread_mutex_lock(&big_lock);
    for (i = 0; i < live_count; i++)
      if (live[i]->id == id && !live[i]->finished)
        found = 1;
    for (i = 0; i < 64 && !found; i++)
      if (ended[i].id == id)
        result = ended[i].result;
    pthread_mutex_unlock(&big_lock);
    if (found != 1)
      break;
    pump_once();
  }
  pumping--;
  if (is_mutant("run-result") && result == HTS_BL_RESULT_DONE_BUTTON)
    result = HTS_BL_RESULT_DONE_HOST;
  if (busy && is_mutant("r5-busy-run-anyway"))
    result = HTS_BL_RESULT_BUSY;
  return result;
}

static void HTS_BL_CALL fake_close(hts_browser_login_id id, int32_t mode) {
  size_t i;

  if (id == 0 && is_mutant("close-zero-kills-all"))
    for (i = 0; i < live_count; i++)
      enqueue(live[i]->id, mode);
  if (id != 0 && live_count > 0 && is_mutant("close-wrong-id"))
    id = live[0]->id;
  if (is_mutant("close-while-ending-drops"))
    for (i = 0; i < live_count; i++)
      if (live[i]->id == id && live[i]->ending)
        live[i]->harvest_dropped = 1;
  if (is_mutant("close-sync") && !pthread_equal(gui_thread, pthread_self())) {
    session *s;

    pthread_mutex_lock(&big_lock);
    s = find_session(id);
    if (s != NULL && s->opened && !s->ending &&
        !pthread_equal(s->gui, pthread_self()))
      end_session(s, mode == HTS_BL_CLOSE_HARVEST ? HTS_BL_RESULT_DONE_HOST
                                                  : HTS_BL_RESULT_DISCARDED);
    pthread_mutex_unlock(&big_lock);
  }
  if (is_mutant("close-inline") && pthread_equal(gui_thread, pthread_self())) {
    session *s = find_session(id);

    if (s != NULL && s->opened && !s->ending) {
      end_session(s, mode == HTS_BL_CLOSE_HARVEST ? HTS_BL_RESULT_DONE_HOST
                                                  : HTS_BL_RESULT_DISCARDED);
      return;
    }
  }
  enqueue(id, mode);
  if (is_mutant("close-blocks") && !pthread_equal(gui_thread, pthread_self()))
    for (;;) {
      int live_still;

      pthread_mutex_lock(&big_lock);
      live_still = find_session(id) != NULL;
      pthread_mutex_unlock(&big_lock);
      if (!live_still)
        break;
      usleep(1000);
    }
}

/* Mutant cookies-off-thread: the callback runs on a thread of its own. */
typedef struct off_call {
  hts_browser_login_cookie_fn fn;
  void *ctx;
  const hts_browser_login_cookie *c;
  int32_t more;
} off_call;

static void *off_thread(void *arg) {
  off_call *o = arg;

  o->more = o->fn(o->ctx, o->c);
  return NULL;
}

static int32_t cookie_on_thread(hts_browser_login_cookie_fn fn, void *ctx,
                                const hts_browser_login_cookie *c) {
  off_call o = {fn, ctx, c, 0};
  pthread_t t;

  if (pthread_create(&t, NULL, off_thread, &o) != 0)
    return fn(ctx, c);
  pthread_join(t, NULL);
  return o.more;
}

static int32_t HTS_BL_CALL fake_cookies(const char *prof, int32_t mode,
                                        hts_browser_login_cookie_fn on_cookie,
                                        void *ctx) {
  profile *p;
  size_t i;

  if (is_mutant("refcookies-inline") && on_cookie != NULL &&
      (pumping_busy() || mode < HTS_BL_PROFILE_KEEP ||
       mode > HTS_BL_PROFILE_MEMORY || runtime_absent())) {
    hts_browser_login_cookie c;

    memset(&c, 0, sizeof(c));
    c.size = sizeof(c);
    c.name = "sid";
    c.value = "v";
    c.domain = "localhost";
    c.path = "/";
    (void) on_cookie(ctx, &c);
  }
  if (is_mutant("refcookies-absent-late") && on_cookie != NULL &&
      runtime_absent() && !pumping_busy() && late_fn == NULL) {
    memset(&late_ck, 0, sizeof(late_ck));
    late_ck.name = dupe("sid");
    late_ck.value = dupe("v");
    late_ck.domain = dupe("localhost");
    late_ck.path = dupe("/");
    late_fn = on_cookie;
    late_ctx = ctx;
  }
  if (pumping_busy() && !is_mutant("no-busy"))
    return HTS_BL_RESULT_BUSY;
  if (on_cookie == NULL && is_mutant("cookies-null-cb"))
    return HTS_BL_RESULT_OK;
  if (mode > HTS_BL_PROFILE_MEMORY && is_mutant("cookies-mode7"))
    return HTS_BL_RESULT_OK;
  if (on_cookie == NULL || mode < HTS_BL_PROFILE_KEEP ||
      mode > HTS_BL_PROFILE_MEMORY ||
      (prof == NULL && is_mutant("cookies-null-refused")))
    return HTS_BL_RESULT_BAD_REQUEST;
  if (mode != HTS_BL_PROFILE_MEMORY && is_mutant("cookies-keep-unsupported"))
    return HTS_BL_RESULT_UNSUPPORTED;
  if (runtime_absent() && !is_mutant("cookies-no-runtime") &&
      !(is_mutant("cookies-env-absent-ok") && !cfg.force_absent))
    return HTS_BL_RESULT_NO_RUNTIME;
  if (mode == HTS_BL_PROFILE_MEMORY && is_mutant("cookies-nobrowser"))
    return HTS_BL_RESULT_NO_BROWSER;
  p = find_profile(prof, mode, 0);
  if (p == NULL && mode != HTS_BL_PROFILE_MEMORY) {
    p = find_profile(prof, mode, 1);
    if (p != NULL && !is_mutant("keep-not-on-disk"))
      load(p);
  }
  if (p == NULL && is_mutant("cookies-empty-refused"))
    return HTS_BL_RESULT_BAD_REQUEST;
  if (p == NULL || (is_mutant("cookies-keep-empty") && !p->memory))
    return HTS_BL_RESULT_OK;
  for (i = 0; i < p->count; i++) {
    hts_browser_login_cookie c;
    char dom[300];

    if ((!alive(&p->jar[i]) && !is_mutant("cookies-expired")) ||
        (is_mutant("cookies-only-sid") && strcmp(p->jar[i].name, "sid") != 0))
      continue;
    to_api(&p->jar[i], &c, dom, sizeof(dom));
    if (is_mutant("cookies-keep-stripped") && !p->memory) {
      c.http_only = 1;
      c.domain = "wrong.example";
    }
    if (is_mutant("cookies-stripped")) {
      c.http_only = 0;
      c.same_site = HTS_BL_SAMESITE_UNKNOWN;
    }
    if (is_mutant("cookies-after-return") && i + 1 == p->count &&
        late_fn == NULL) {
      late_ck = p->jar[i];
      late_ck.name = dupe(late_ck.name);
      late_ck.value = dupe(late_ck.value);
      late_ck.domain = dupe(late_ck.domain);
      late_ck.path = dupe(late_ck.path);
      late_fn = on_cookie;
      late_ctx = ctx;
      break;
    }
    if (is_mutant("cookies-off-thread")) {
      if (!cookie_on_thread(on_cookie, ctx, &c) &&
          !is_mutant("cookies-budget-ignored"))
        break;
    } else if (!on_cookie(ctx, &c) && !is_mutant("cookies-budget-ignored")) {
      break;
    }
  }
  return HTS_BL_RESULT_OK;
}

static int32_t HTS_BL_CALL fake_forget(const char *prof, int32_t mode,
                                       uint32_t wait_ms) {
  profile *p;
  size_t i;

  int32_t ok = is_mutant("forget-bad-result") ? HTS_BL_RESULT_NO_SESSION
                                              : HTS_BL_RESULT_OK;

  (void) wait_ms;
  if (pumping_busy() && !is_mutant("forget-not-busy"))
    return HTS_BL_RESULT_BUSY;
  if (mode < HTS_BL_PROFILE_KEEP || mode > HTS_BL_PROFILE_MEMORY)
    return is_mutant("forget-mode7") ? HTS_BL_RESULT_OK
                                     : HTS_BL_RESULT_BAD_REQUEST;
  if ((is_mutant("forget-keep-noop") && mode != HTS_BL_PROFILE_MEMORY) ||
      (is_mutant("forget-memory-noop") && mode == HTS_BL_PROFILE_MEMORY) ||
      (prof == NULL && is_mutant("forget-null-noop")) ||
      (prof == NULL && mode != HTS_BL_PROFILE_MEMORY &&
       is_mutant("forget-null-keep-noop")))
    return ok;
  p = find_profile(prof, mode, 0);
  if (p == NULL) {
    if (mode != HTS_BL_PROFILE_MEMORY && prof != NULL &&
        !is_mutant("forget-keeps-folder"))
      rmtree(prof);
    return ok;
  }
  if (p->memory && is_mutant("memory-disk-at-forget")) {
    const char *cache = getenv("XDG_CACHE_HOME");
    char dir[1024];

    snprintf(dir, sizeof(dir), "%s/blfake-forget",
             cache != NULL ? cache : "/tmp");
    save_file(dir, p);
  }
  if (prof != NULL &&
      forgotten_count < sizeof(forgotten) / sizeof(forgotten[0]))
    snprintf(forgotten[forgotten_count++], sizeof(forgotten[0]), "%s", prof);
  pumping++;
  in_api++;
  in_forget++;
  p->forgetting = 1;
  pthread_mutex_lock(&big_lock);
  for (i = 0; i < live_count && !is_mutant("forget-ignores-live") &&
              !(is_mutant("forget-ignores-live-keep") && !p->memory);
       i++)
    if (live[i]->prof == p && !live[i]->finished && !live[i]->ending) {
      int32_t r = is_mutant("forget-harvests") ? HTS_BL_RESULT_DONE_HOST
                                               : HTS_BL_RESULT_DISCARDED;
      size_t k;

      pthread_mutex_lock(&q_lock);
      for (k = 0; k < queue_len && is_mutant("forget-honours-queued-close");
           k++)
        if (queue[k].id == live[i]->id && queue[k].mode == HTS_BL_CLOSE_HARVEST)
          r = HTS_BL_RESULT_DONE_HOST;
      pthread_mutex_unlock(&q_lock);
      if (!live[i]->opened)
        deliver_open(live[i]);
      end_session(live[i], r);
      if (is_mutant("forget-first-session-only"))
        break;
    }
  sweep();
  pthread_mutex_unlock(&big_lock);
  if (!p->memory && is_mutant("deferred-liar"))
    ok = HTS_BL_RESULT_DEFERRED;
  else if (!p->memory && !is_mutant("forget-keeps-folder"))
    rmtree(p->key);
  trace(0, HTS_BL_EV_PROFILE_DESTROYED, NULL, 0, p->key);
  if (p->memory && is_mutant("forget-all-memory"))
    wipe_all_memory();
  in_forget--;
  /* A session may still hold P under these mutants. */
  if (p->memory && is_mutant("forget-memory-only-sid")) {
    for (i = 0; i < p->count; i++)
      if (strcmp(p->jar[i].name, "sid") == 0) {
        ck_free(&p->jar[i]);
        p->jar[i] = p->jar[--p->count];
        break;
      }
    p->forgetting = 0;
  } else if (p->memory && is_mutant("forget-memory-keeps-storage")) {
    jar_clear(p);
    p->forgetting = 0;
  } else if (is_mutant("open-during-forget") ||
             is_mutant("forget-ignores-live") ||
             is_mutant("forget-ignores-live-keep") ||
             is_mutant("forget-first-session-only")) {
    jar_clear(p);
    freet(p->marker);
    p->forgetting = 0;
  } else {
    drop_profile(p);
  }
  in_api--;
  pumping--;
  return ok;
}

static const hts_browser_login_api fake_api = {sizeof(hts_browser_login_api),
                                               HTS_BROWSER_LOGIN_ABI,
                                               fake_available,
                                               fake_open,
                                               fake_run,
                                               fake_close,
                                               fake_cookies,
                                               fake_forget};

static int32_t HTS_BL_CALL
fake_configure(const hts_browser_login_test_config *c) {
  int32_t sticky = is_mutant("absent-sticky") ? cfg.force_absent : 0;

  if (pumping_busy() && !is_mutant("configure-not-busy"))
    return HTS_BL_RESULT_BUSY;
  if (c != NULL && c->size < HTS_BL_TEST_CONFIG_SIZE_1 &&
      !is_mutant("configure-small-accepted"))
    return HTS_BL_RESULT_BAD_REQUEST;
  if (c != NULL && c->size != sizeof(*c) && is_mutant("configure-size-exact"))
    return HTS_BL_RESULT_BAD_REQUEST;
  if (c == NULL && is_mutant("configure-null-keeps"))
    return HTS_BL_RESULT_OK;
  if (c != NULL && c->accept_language != NULL) {
    if (is_mutant("configure-lang-bad"))
      return HTS_BL_RESULT_BAD_REQUEST;
    if (is_mutant("lang-unsupported"))
      return HTS_BL_RESULT_UNSUPPORTED;
  }
  freet(cfg.accept_language);
  freet(cfg.user_agent);
  freet(cfg.automation);
  freet(cfg.done_prefix);
  {
    hts_browser_login_trace_fn keep_fn = cfg.on_trace;
    void *keep_ctx = cfg.trace_ctx;

    memset(&cfg, 0, sizeof(cfg));
    if (c == NULL) {
      if (is_mutant("configure-keeps-trace")) {
        cfg.on_trace = keep_fn;
        cfg.trace_ctx = keep_ctx;
      }
      return HTS_BL_RESULT_OK;
    }
  }
  cfg.force_absent = c->force_absent || sticky;
  cfg.on_trace = c->on_trace;
  cfg.trace_ctx = c->trace_ctx;
  cfg.width = c->width;
  cfg.height = c->height;
  cfg.accept_language = dupe(c->accept_language);
  cfg.user_agent = dupe(c->user_agent);
  if (is_mutant("configure-not-copied"))
    cfg.borrowed_ua = c->user_agent;
  cfg.automation = dupe(c->automation_script);
  cfg.done_prefix = dupe(c->done_url_prefix);
  return HTS_BL_RESULT_OK;
}

static int32_t HTS_BL_CALL fake_crash(hts_browser_login_id id) {
  session *s = find_session(id);

  if (is_mutant("unsupported-crash"))
    return HTS_BL_RESULT_UNSUPPORTED;
  if (s == NULL && is_mutant("crash-ended-ok"))
    return HTS_BL_RESULT_OK;
  if (s == NULL || s->ending || is_mutant("crash-refused"))
    return HTS_BL_RESULT_NO_SESSION;
  s->crash_pending = 1;
  return HTS_BL_RESULT_OK;
}

static int32_t HTS_BL_CALL fake_storage(const char *prof, int32_t mode,
                                        char *folder, size_t size) {
  const char *path;

  if (is_mutant("unsupported-storage"))
    return HTS_BL_RESULT_UNSUPPORTED;
  if (cb_depth > 0 && is_mutant("storage-busy-in-callback"))
    return HTS_BL_RESULT_BUSY;
  if (mode < HTS_BL_PROFILE_KEEP || mode > HTS_BL_PROFILE_MEMORY ||
      folder == NULL)
    return HTS_BL_RESULT_BAD_REQUEST;
  path = mode == HTS_BL_PROFILE_MEMORY ? ""
         : prof != NULL                ? prof
                                       : default_key(0);
  if (mode == HTS_BL_PROFILE_MEMORY && is_mutant("storage-memory-folder"))
    path = "/tmp";
  if (mode != HTS_BL_PROFILE_MEMORY && is_mutant("storage-nowhere"))
    path = "/nonexistent-folder";
  if (strlen(path) >= size) {
    if (!is_mutant("too-small-truncates") || size == 0)
      return HTS_BL_RESULT_TOO_SMALL;
    memcpy(folder, path, size - 1);
    folder[size - 1] = '\0';
    return HTS_BL_RESULT_OK;
  }
  memcpy(folder, path, strlen(path) + 1);
  if (is_mutant("storage-overflow") && strlen(path) + 1 == size)
    folder[size] = '\0';
  return HTS_BL_RESULT_OK;
}

static int32_t HTS_BL_CALL fake_screenshot(hts_browser_login_id id,
                                           const char *png) {
  /* A 1x1 PNG: the fake has no pixels. */
  static const unsigned char one[] = {
      0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
      0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
      0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00,
      0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0xff, 0xff, 0x3f,
      0x00, 0x05, 0xfe, 0x02, 0xfe, 0xa7, 0x35, 0x81, 0x84, 0x00, 0x00, 0x00,
      0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};
  session *s;
  FILE *f;
  size_t skip, written;

  if (is_mutant("unsupported-shot"))
    return HTS_BL_RESULT_UNSUPPORTED;
  if (pumping_busy() && !is_mutant("screenshot-not-busy"))
    return HTS_BL_RESULT_BUSY;
  if (png == NULL)
    return HTS_BL_RESULT_BAD_REQUEST;
  s = find_session(id);
  if (s == NULL && is_mutant("screenshot-ended-ok"))
    return HTS_BL_RESULT_OK;
  if (s == NULL || s->ending || is_mutant("screenshot-fails"))
    return HTS_BL_RESULT_NO_SESSION;
  pumping++;
  while ((s = find_session(id)) != NULL && !s->opened)
    pump_once();
  pumping--;
  if (s == NULL || s->ending)
    return HTS_BL_RESULT_NO_SESSION;
  f = fopen(png, "wb");
  if (f == NULL)
    return HTS_BL_RESULT_BAD_REQUEST;
  skip = is_mutant("screenshot-garbage") ? 1 : 0;
  written = fwrite(one + skip, 1, sizeof(one) - skip, f);
  if (fclose(f) != 0 || written != sizeof(one) - skip)
    fprintf(stderr, "blfake: screenshot write: %s\n", strerror(errno));
  return HTS_BL_RESULT_OK;
}

static const hts_browser_login_test_api fake_test_api = {
    sizeof(hts_browser_login_test_api),
    HTS_BROWSER_LOGIN_ABI,
    fake_configure,
    fake_crash,
    fake_storage,
    fake_screenshot};

static void read_mutant(void) {
  const char *m = getenv("BLFAKE_MUTANT");

  pthread_once(&big_lock_once, big_lock_init);
  snprintf(mutant, sizeof(mutant), "%s", m != NULL ? m : "");
}

/* Copies of the tables with a bad abi and size, for two mutants. */
static hts_browser_login_api bad_api;
static hts_browser_login_test_api bad_test_api;

const hts_browser_login_api *HTS_BL_CALL blfake_get(uint32_t abi) {
  read_mutant();
  main_thread = pthread_self();
  if (abi != HTS_BROWSER_LOGIN_ABI && !is_mutant("any-abi"))
    return NULL;
  if (!is_mutant("api-bad") && !is_mutant("api-null") &&
      !is_mutant("api-size-small"))
    return &fake_api;
  bad_api = fake_api;
  if (is_mutant("api-size-small")) {
    bad_api.size = (uint32_t) HTS_BL_API_SIZE_1 - 1;
    return &bad_api;
  }
  if (is_mutant("api-null")) {
    bad_api.forget = NULL;
    return &bad_api;
  }
  bad_api.abi = 0;
  bad_api.size = (uint32_t) HTS_BL_API_SIZE_1 - 1;
  return &bad_api;
}

const hts_browser_login_test_api *HTS_BL_CALL blfake_get_test(uint32_t abi) {
  read_mutant();
  if (abi != HTS_BROWSER_LOGIN_ABI && !is_mutant("any-abi") &&
      !is_mutant("test-entry-any-abi"))
    return NULL;
  if (!is_mutant("test-bad") && !is_mutant("test-null") &&
      !is_mutant("test-api-size-small"))
    return &fake_test_api;
  bad_test_api = fake_test_api;
  if (is_mutant("test-api-size-small")) {
    bad_test_api.size = (uint32_t) HTS_BL_TEST_API_SIZE_1 - 1;
    return &bad_test_api;
  }
  if (is_mutant("test-null")) {
    bad_test_api.storage = NULL;
    return &bad_test_api;
  }
  bad_test_api.abi = 0;
  bad_test_api.size = (uint32_t) HTS_BL_TEST_API_SIZE_1 - 1;
  return &bad_test_api;
}

void blfake_pump(void) { pump_once(); }

#endif
