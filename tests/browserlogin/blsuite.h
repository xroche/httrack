/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2026 Xavier Roche and other contributors */
#ifndef BLSUITE_H
#define BLSUITE_H

#include "htsbrowserlogin.h"
#include "htsbrowserlogin_test.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A condition the suite waits for. Returns nonzero once it holds. */
typedef int (*blsuite_pred_fn)(void *arg);

/* The host's message loop. It pumps the GUI thread's events until DONE(ARG)
   returns nonzero or TIMEOUT_MS have passed, and returns DONE(ARG)'s last
   answer. The suite calls it only from the thread that called blsuite_run(),
   which must be the GUI thread the backend's callbacks run on. */
typedef int (*blsuite_host_loop_fn)(void *ctx, blsuite_pred_fn done, void *arg,
                                    uint32_t timeout_ms);

/* One result line. VERDICT is "FAIL", "SKIP" or "NOTE". CASE_NAME names the
   case and TEXT says what was checked. LINE is the check's line in blsuite.c.
 */
typedef void (*blsuite_report_fn)(void *ctx, const char *verdict,
                                  const char *case_name, const char *text,
                                  int line);

typedef struct blsuite_options {
  /* Which row of the engine table applies: "fake", "webview2", "qt" or
     "wkwebview". The row says what the engine may skip. */
  const char *engine;
  /* The ready file blserver.py wrote. */
  const char *ready_file;
  /* A folder that HOME, TMPDIR, the XDG_* variables (on Windows LOCALAPPDATA,
     APPDATA, TMP, TEMP and USERPROFILE) and the current directory all point
     into, so the suite can scan everything the backend writes. */
  const char *scratch;
  /* Nonzero: run only the runtime-absent case. The suite then points the
     runtime variables at an empty folder before its first call. */
  int absent_leg;
  /* Optional: the entry points, so the suite checks they refuse an unknown
     ABI. */
  hts_browser_login_get_fn get;
  hts_browser_login_get_test_fn get_test;
  /* Optional: gets each FAIL, SKIP and NOTE. NULL prints them to stdout. */
  blsuite_report_fn report;
  void *report_ctx;
} blsuite_options;

/* Runs the conformance suite against API and TEST_API on the GUI thread, using
   LOOP with LOOP_CTX whenever it waits for the backend. Prints one line per
   FAIL, SKIP and NOTE, then a "PASS summary" or "FAIL summary" line. Returns
   the number of failed checks, or -1 when the options or the ready file are
   unusable. Call it once per process. */
int blsuite_run(const hts_browser_login_api *api,
                const hts_browser_login_test_api *test_api,
                blsuite_host_loop_fn loop, void *loop_ctx,
                const blsuite_options *options);

#ifdef __cplusplus
}
#endif

#endif
