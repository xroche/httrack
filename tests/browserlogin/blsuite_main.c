/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2026 Xavier Roche and other contributors */
/* The blsuite program: loads a backend, or the built-in fake, and runs the
   conformance suite on it with a simple message loop. Built with
   BLSUITE_WITH_FAKE, it can also run the fake, which is GPL test code. */
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif

#include <locale.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#endif
#else
#include <dlfcn.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#endif

#include "blsuite.h"
/* The fake is POSIX only. */
#if defined(BLSUITE_WITH_FAKE) && !defined(_WIN32)
#define WITH_FAKE 1
#include "blfake.h"
#include "blhttp.h"
#endif

#ifndef _WIN32
static pid_t parent;

/* A runner killed mid-run cannot reach our process group, so end with it. */
static void *orphan_watch(void *arg) {
  (void) arg;
  while (getppid() == parent)
    sleep(1);
  _exit(4);
  return NULL;
}
#endif

static unsigned long long now_ms(void) {
#ifdef _WIN32
  return GetTickCount64();
#else
  struct timespec ts;

  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (unsigned long long) ts.tv_sec * 1000 +
         (unsigned long long) ts.tv_nsec / 1000000;
#endif
}

/* Turns the loop once for a loaded backend: it dispatches Windows messages,
   or else it naps. */
static void pump_loaded(void) {
#ifdef _WIN32
  MSG msg;

  if (MsgWaitForMultipleObjects(0, NULL, FALSE, 2, QS_ALLINPUT) ==
      WAIT_OBJECT_0)
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageA(&msg);
    }
#else
  struct timespec ts = {0, 2000000L};

  nanosleep(&ts, NULL);
#endif
}

/* This is the host loop blsuite_run() asks for. CTX points to the pump. */
static int loop(void *ctx, blsuite_pred_fn done, void *arg,
                uint32_t timeout_ms) {
  void (*pump)(void) = *(void (**)(void)) ctx;
  unsigned long long end = now_ms() + timeout_ms;
  int r;

  while (!(r = done(arg)) && now_ms() < end)
    pump();
  return r;
}

/* With --report-callback, the lines go through blsuite_options.report, as a
   GUI gets them, and the program checks the report contract. */
typedef struct report_count {
  int fails, summaries, after_summary;
  blsuite_verdict summary;
} report_count;

static void report_line(void *ctx, blsuite_verdict verdict,
                        const char *case_name, const char *text, int line) {
  static const char *const names[] = {"FAIL", "SKIP", "NOTE", "PASS"};
  report_count *c = ctx;
  const char *name = (unsigned) verdict < 4 ? names[verdict] : "?";

  c->after_summary += c->summaries;
  if (line == 0 && strcmp(case_name, "summary") == 0) {
    c->summaries++;
    c->summary = verdict;
  } else if (verdict == BLSUITE_FAIL) {
    c->fails++;
  }
  if (line > 0)
    printf("%s %s: %s [blsuite.c:%d]\n", name, case_name, text, line);
  else
    printf("%s %s: %s\n", name, case_name, text);
  fflush(stdout);
}

static void usage(void) {
  fprintf(stderr,
          "usage: blsuite --ready FILE --scratch DIR [--backend LIB]\n"
          "               [--engine fake|webview2|qt|wkwebview] "
          "[--absent-leg]\n"
          "               [--report-callback] [--skip-case NAME]...\n"
          "       blsuite --probe-tls: exit 0 when the fake speaks https\n");
}

int main(int argc, char **argv) {
  blsuite_options o;
  const char *backend = NULL;
  void (*pump)(void) = pump_loaded;
  const hts_browser_login_api *api;
  const hts_browser_login_test_api *tapi;
  report_count count;
  const char *skip_cases[8] = {NULL};
  size_t nskip = 0;
  int i, r;

  memset(&o, 0, sizeof(o));
  o.skip_cases = skip_cases;
  memset(&count, 0, sizeof(count));
  for (i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--ready") == 0 && i + 1 < argc)
      o.ready_file = argv[++i];
    else if (strcmp(argv[i], "--scratch") == 0 && i + 1 < argc)
      o.scratch = argv[++i];
    else if (strcmp(argv[i], "--backend") == 0 && i + 1 < argc)
      backend = argv[++i];
    else if (strcmp(argv[i], "--engine") == 0 && i + 1 < argc)
      o.engine = argv[++i];
    else if (strcmp(argv[i], "--absent-leg") == 0)
      o.absent_leg = 1;
    else if (strcmp(argv[i], "--skip-case") == 0 && i + 1 < argc &&
             nskip + 1 < sizeof(skip_cases) / sizeof(skip_cases[0]))
      skip_cases[nskip++] = argv[++i];
    else if (strcmp(argv[i], "--report-callback") == 0) {
      o.report = report_line;
      o.report_ctx = &count;
    }
#ifdef WITH_FAKE
    else if (strcmp(argv[i], "--probe-tls") == 0)
      return bl_http_has_tls() ? 0 : 1;
#endif
    else {
      usage();
      return 2;
    }
  }
  if (o.ready_file == NULL || o.scratch == NULL) {
    usage();
    return 2;
  }
  /* A GUI runs the suite in the user's number format, so do the same. */
  setlocale(LC_NUMERIC, "");
#ifndef _WIN32
  {
    pthread_t t;

    parent = getppid();
    if (pthread_create(&t, NULL, orphan_watch, NULL) == 0)
      pthread_detach(t);
  }
#endif
  if (backend != NULL) {
#ifdef _WIN32
    HMODULE lib = LoadLibraryA(backend);

    if (lib != NULL) {
      o.get = (hts_browser_login_get_fn) (void (*)(void)) GetProcAddress(
          lib, HTS_BROWSER_LOGIN_ENTRY);
      o.get_test = (hts_browser_login_get_test_fn) (void (*)(
          void)) GetProcAddress(lib, HTS_BROWSER_LOGIN_TEST_ENTRY);
    }
#else
    void *lib = dlopen(backend, RTLD_NOW | RTLD_LOCAL);

    if (lib != NULL) {
      *(void **) &o.get = dlsym(lib, HTS_BROWSER_LOGIN_ENTRY);
      *(void **) &o.get_test = dlsym(lib, HTS_BROWSER_LOGIN_TEST_ENTRY);
    }
#endif
    if (o.get == NULL || o.get_test == NULL) {
      fprintf(stderr, "blsuite: %s exports no %s and %s\n", backend,
              HTS_BROWSER_LOGIN_ENTRY, HTS_BROWSER_LOGIN_TEST_ENTRY);
      return 2;
    }
  } else {
#ifdef WITH_FAKE
    o.get = blfake_get;
    o.get_test = blfake_get_test;
    pump = blfake_pump;
    if (o.engine == NULL)
      o.engine = "fake";
#else
    fprintf(stderr, "blsuite: no built-in backend, pass --backend\n");
    return 2;
#endif
  }
  if (o.engine == NULL) {
    fprintf(stderr, "blsuite: --engine names the backend's row\n");
    return 2;
  }
  api = o.get(HTS_BROWSER_LOGIN_ABI);
  tapi = o.get_test(HTS_BROWSER_LOGIN_ABI);
  if (api == NULL || tapi == NULL) {
    fprintf(stderr, "blsuite: the backend serves no ABI %d table\n",
            HTS_BROWSER_LOGIN_ABI);
    return 2;
  }
  r = blsuite_run(api, tapi, loop, &pump, &o);
  if (r < 0) {
    fprintf(stderr, "blsuite: unknown engine or --skip-case, or unreadable "
                    "ready file\n");
    return 2;
  }
  if (o.report != NULL) {
    if (count.summaries != 1 || count.after_summary != 0 || count.fails != r ||
        (count.summary == BLSUITE_PASS) != (r == 0)) {
      fprintf(stderr,
              "blsuite: the report callback got %d FAIL line(s) for %d "
              "failure(s) and %d summaries\n",
              count.fails, r, count.summaries);
      return 3;
    }
    printf("blsuite: the report callback got %d FAIL line(s) and the "
           "summary\n",
           count.fails);
  }
  return r > 0 ? 1 : 0;
}
