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

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <time.h>
#endif

#include "blsuite.h"
/* The fake is POSIX only. */
#if defined(BLSUITE_WITH_FAKE) && !defined(_WIN32)
#define WITH_FAKE 1
#include "blfake.h"
#include "blhttp.h"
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

/* One turn of the loop for a loaded backend: Windows messages, else a nap. */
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

/* The host loop blsuite_run() asks for. CTX is the pump to turn. */
static int loop(void *ctx, blsuite_pred_fn done, void *arg,
                uint32_t timeout_ms) {
  void (*pump)(void) = *(void (**)(void)) ctx;
  unsigned long long end = now_ms() + timeout_ms;
  int r;

  while (!(r = done(arg)) && now_ms() < end)
    pump();
  return r;
}

static void usage(void) {
  fprintf(stderr,
          "usage: blsuite --ready FILE --scratch DIR [--backend LIB]\n"
          "               [--engine fake|webview2|qt|wkwebview] "
          "[--absent-leg]\n"
          "       blsuite --probe-tls: exit 0 when the fake speaks https\n");
}

int main(int argc, char **argv) {
  blsuite_options o;
  const char *backend = NULL;
  void (*pump)(void) = pump_loaded;
  const hts_browser_login_api *api;
  const hts_browser_login_test_api *tapi;
  int i, r;

  memset(&o, 0, sizeof(o));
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
    fprintf(stderr, "blsuite: unknown engine, or unreadable ready file\n");
    return 2;
  }
  return r > 0 ? 1 : 0;
}
