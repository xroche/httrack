/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2026 Xavier Roche and other contributors */
#ifndef BLSUITE_H
#define BLSUITE_H

#include "htsbrowserlogin.h"
#include "htsbrowserlogin_test.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A condition the suite waits for. Returns nonzero once it holds. It may scan
   a folder tree, so the loop calls it once per turn, not in a busy spin. */
typedef int (*blsuite_pred_fn)(void *arg);

/* The host's message loop. It pumps the GUI thread's events until DONE(ARG)
   returns nonzero or TIMEOUT_MS have passed, and returns DONE(ARG)'s last
   answer. The suite calls it only from the thread that called blsuite_run(),
   which must be the GUI thread the backend's callbacks run on. */
typedef int (*blsuite_host_loop_fn)(void *ctx, blsuite_pred_fn done, void *arg,
                                    uint32_t timeout_ms);

/* What one result line says. */
typedef enum blsuite_verdict {
  BLSUITE_FAIL, /* a check failed */
  BLSUITE_SKIP, /* the engine's row allows this case or call to be skipped */
  BLSUITE_NOTE, /* a check ran with less coverage than usual */
  BLSUITE_PASS  /* only in the summary: nothing failed */
} blsuite_verdict;

/* One result line. CASE_NAME names the case and TEXT says what was checked.
   LINE is the check's line in blsuite.c. The last call has CASE_NAME
   "summary", LINE 0, VERDICT BLSUITE_PASS or BLSUITE_FAIL, and TEXT with the
   failure and skip counts. CASE_NAME and TEXT live only during the call. The
   suite calls REPORT on the thread that called blsuite_run(), and never while
   it holds its own lock, so REPORT may pump the host loop. */
typedef void (*blsuite_report_fn)(void *ctx, blsuite_verdict verdict,
                                  const char *case_name, const char *text,
                                  int line);

/* The options. blsuite_run() reads them, and every string in them, until it
   returns. */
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
  /* Optional: the entry points. When one is NULL, the suite skips the check
     that it refuses an unknown ABI. */
  hts_browser_login_get_fn get;
  hts_browser_login_get_test_fn get_test;
  /* Optional: gets every result line, then the summary. NULL prints them to
     stdout as "FAIL case: text [blsuite.c:LINE]". */
  blsuite_report_fn report;
  void *report_ctx;
  /* Optional: a NULL-terminated list of cases to leave out, each reported as
     a NOTE. Only "popup" can be left out. */
  const char *const *skip_cases;
} blsuite_options;

/* Runs the conformance suite against API and TEST_API, using LOOP with
   LOOP_CTX whenever it waits for the backend. Call it once per process, on the
   GUI thread. The environment and the current directory must point into
   OPTIONS->scratch before the backend loads, because a backend reads them at
   load time. For an in-process backend, that is before the GUI starts, and
   XDG_RUNTIME_DIR counts too. Each FAIL, SKIP and NOTE goes to
   OPTIONS->report, then the summary does. Returns the number of failed
   checks. Returns -1, with no report, when a pointer argument or a required
   option is NULL, the engine is unknown, a skipped case cannot be left out,
   the ready file or the automation script it names cannot be read, or the
   server address in it is unusable. */
int blsuite_run(const hts_browser_login_api *api,
                const hts_browser_login_test_api *test_api,
                blsuite_host_loop_fn loop, void *loop_ctx,
                const blsuite_options *options);

#ifdef __cplusplus
}
#endif

#endif
