/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2026 Xavier Roche and other contributors */
/* clang-format must not rewrap this reviewed spec text. */
/* clang-format off */
#ifndef HTS_BROWSER_LOGIN_TEST_H
#define HTS_BROWSER_LOGIN_TEST_H

#include "htsbrowserlogin.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Exported only by a backend built with HTS_BROWSER_LOGIN_TEST defined. */
#define HTS_BROWSER_LOGIN_TEST_ENTRY "hts_browser_login_get_test"

/* An appended result code: this engine cannot do the test call. */
#define HTS_BL_RESULT_UNSUPPORTED 19

#define HTS_BL_EV_OPEN 0
#define HTS_BL_EV_NAV_START 1        /* url = the main-frame target */
#define HTS_BL_EV_NAV_DONE 2         /* url, status = HTTP status or -1 when unknown */
#define HTS_BL_EV_COOKIE 3           /* detail = cookie name */
#define HTS_BL_EV_CLEAR 4
#define HTS_BL_EV_CLOSE 5            /* status = HTS_BL_RESULT_* */
#define HTS_BL_EV_PROFILE_CREATED 6  /* detail = profile */
#define HTS_BL_EV_PROFILE_DESTROYED 7
#define HTS_BL_EV_RENDERER_CRASH 8

typedef void(HTS_BL_CALL *hts_browser_login_trace_fn)(void *ctx, hts_browser_login_id id,
                                                      int32_t event, const char *url,
                                                      int32_t status, const char *detail);

/* Applies to every session opened after configure(). Zero or NULL keeps the default. */
typedef struct hts_browser_login_test_config {
  uint32_t size;
  int32_t force_absent; /* 1: available() answers 0 and open() NO_RUNTIME */
  hts_browser_login_trace_fn on_trace;
  void *trace_ctx;      /* no longer used once configure() returns again */
  int32_t width;        /* fixed web view size in logical pixels, overriding the request */
  int32_t height;
  const char *accept_language;
  const char *user_agent;
  const char *automation_script; /* runs after each main-frame load */
  const char *done_url_prefix;   /* a main-frame load under it ends as DONE_BUTTON */
} hts_browser_login_test_config;

typedef struct hts_browser_login_test_api {
  uint32_t size;
  uint32_t abi;
  /* Copies CONFIG and its strings. NULL restores the defaults. GUI thread only. */
  int32_t(HTS_BL_CALL *configure)(const hts_browser_login_test_config *config);
  int32_t(HTS_BL_CALL *crash_renderer)(hts_browser_login_id id);
  /* The folder PROFILE keeps on disk, or "" when it keeps none. TOO_SMALL if it does not fit. */
  int32_t(HTS_BL_CALL *storage)(const char *profile, int32_t profile_mode, char *folder,
                                size_t folder_size);
  /* Pumps the host loop until the PNG is written. NO_SESSION if the session ended meanwhile. */
  int32_t(HTS_BL_CALL *screenshot)(hts_browser_login_id id, const char *png_path);
} hts_browser_login_test_api;

#define HTS_BL_TEST_CONFIG_SIZE_1 \
  (offsetof(hts_browser_login_test_config, done_url_prefix) + sizeof(const char *))
#define HTS_BL_TEST_API_SIZE_1 (offsetof(hts_browser_login_test_api, screenshot) + sizeof(void (*)(void)))

/* Takes HTS_BROWSER_LOGIN_ABI, under the same versioning and size rules as the main table. */
typedef const hts_browser_login_test_api *(HTS_BL_CALL *hts_browser_login_get_test_fn)(
    uint32_t abi);

#ifdef __cplusplus
}
#endif

/* clang-format on */
#endif
