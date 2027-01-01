/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2026 Xavier Roche and other contributors */
/* clang-format must not rewrap this reviewed spec text. */
/* clang-format off */
#ifndef HTS_BROWSER_LOGIN_H
#define HTS_BROWSER_LOGIN_H

#include <stddef.h>
#include <stdint.h>

/* The browser login window API, shared by every GUI backend: WebView2 (WhttBrowserLogin.dll),
   Qt WebEngine (in HTTraQt) and WKWebView. libhttrack reserves the hts_browser_login prefix
   for it and defines none of these names. Every string is UTF-8. */

#ifdef _WIN32
#define HTS_BL_CALL __cdecl
#else
#define HTS_BL_CALL
#endif

/* The only version of this API, separate from libhttrack's soname. A field appended to a
   struct after ABI 1 needs no bump, under the size rules below. Any other change does. */
#define HTS_BROWSER_LOGIN_ABI 1

/* The one symbol a loadable backend exports, of type hts_browser_login_get_fn. */
#define HTS_BROWSER_LOGIN_ENTRY "hts_browser_login_get"

/* Size rules, for every struct with a size field:
   - The writer sets size to sizeof() as it was built.
   - A reader accepts any size at or above the struct's ABI 1 size, given below, reads the
     fields that end within size, and treats the others as zero or NULL.
   - Before calling an api member appended after ABI 1, the host checks HTS_BL_HAS() and
     that the member is not NULL. */
#define HTS_BL_HAS(ptr, type, member) \
  ((ptr)->size >= offsetof(type, member) + sizeof(((type *) 0)->member))

/* Results. on_finished, run() and the calls that return int32_t use them. */
#define HTS_BL_RESULT_NONE 0         /* never returned, so a zeroed result reads as nothing */
#define HTS_BL_RESULT_DONE_BUTTON 1  /* Done, or done_url_prefix matched: cookies harvested */
#define HTS_BL_RESULT_DONE_WINDOW 2  /* the window's close button: cookies harvested */
#define HTS_BL_RESULT_DONE_HOST 3    /* close(HTS_BL_CLOSE_HARVEST): cookies harvested */
#define HTS_BL_RESULT_DISCARDED 4    /* close(HTS_BL_CLOSE_DISCARD) or forget(): no cookies */
#define HTS_BL_RESULT_OK 5           /* a call other than a session succeeded */
#define HTS_BL_RESULT_BAD_REQUEST 10 /* a size below the ABI 1 size, or a bad argument */
#define HTS_BL_RESULT_NO_RUNTIME 11  /* no browser runtime is installed */
#define HTS_BL_RESULT_NO_APARTMENT 12 /* Windows: the calling thread is multi-threaded */
#define HTS_BL_RESULT_NO_WINDOW 13   /* the backend's own window would not open */
#define HTS_BL_RESULT_NO_BROWSER 14  /* a runtime is installed, and it would not start */
#define HTS_BL_RESULT_BROWSER_GONE 15 /* the browser process died during the session */
#define HTS_BL_RESULT_BUSY 16        /* this call is not allowed here: see the reentrancy table */
#define HTS_BL_RESULT_NO_SESSION 17  /* the session id is unknown or has ended */
#define HTS_BL_RESULT_TOO_SMALL 18   /* an output buffer is too small: nothing was written */
#define HTS_BL_RESULT_UNSUPPORTED 19 /* this backend cannot do this call; nothing changed */
#define HTS_BL_RESULT_DEFERRED 20    /* forget(): the folder is deleted at the backend's next load */

/* profile_mode */
#define HTS_BL_PROFILE_KEEP 0   /* the profile folder survives the session */
#define HTS_BL_PROFILE_FRESH 1  /* the backend empties the profile before the window opens */
#define HTS_BL_PROFILE_MEMORY 2 /* login data stays in memory until forget() */

/* close() mode */
#define HTS_BL_CLOSE_HARVEST 0
#define HTS_BL_CLOSE_DISCARD 1

/* Indexes into the request's texts table. A NULL entry, or an index past text_count,
   gets the backend's English. */
#define HTS_BL_TEXT_TITLE 0
#define HTS_BL_TEXT_GO 1
#define HTS_BL_TEXT_DONE 2
#define HTS_BL_TEXT_CLEAR 3
#define HTS_BL_TEXT_HELP 4
#define HTS_BL_TEXT_TLS_ERROR 5
#define HTS_BL_TEXT_CRASH 6
#define HTS_BL_TEXT_MESSAGE 7 /* a line above the page, for example for a re-login */
#define HTS_BL_TEXT_OK 8     /* the OK button of a JavaScript alert, confirm or prompt */
#define HTS_BL_TEXT_CANCEL 9 /* the Cancel button of a JavaScript confirm or prompt */

/* same_site */
#define HTS_BL_SAMESITE_UNKNOWN (-1)
#define HTS_BL_SAMESITE_NONE 0
#define HTS_BL_SAMESITE_LAX 1
#define HTS_BL_SAMESITE_STRICT 2

/* The longest a harvest may take before the session ends as BROWSER_GONE. cookies() has the
   same bound and then answers NO_BROWSER. */
#define HTS_BL_HARVEST_MAX_MS 10000

/* Fits any runtime version available() reports. */
#define HTS_BL_VERSION_MAX 64

#ifdef __cplusplus
extern "C" {
#endif

/* A session id. Ids are never reused in a process, so a call with an ended id is safe and
   answers HTS_BL_RESULT_NO_SESSION. Zero is never a session. */
typedef uint64_t hts_browser_login_id;

/* No padding on any target, and expires sits at offset 8 everywhere. The later offsets
   differ between 32-bit and 64-bit, as pointers do. */
typedef struct hts_browser_login_cookie {
  uint32_t size;     /* ABI 1 size: through reserved */
  int32_t secure;    /* 0 or 1 */
  int64_t expires;   /* seconds since the epoch, -1 for a session cookie */
  const char *name;
  const char *value;
  const char *domain;
  const char *path; /* NULL or "" means "/" */
  int32_t http_only; /* 0 or 1 */
  int32_t host_only; /* 1: the domain has no leading dot and the cookie skips subdomains */
  int32_t same_site; /* HTS_BL_SAMESITE_* */
  int32_t reserved;  /* zero */
} hts_browser_login_cookie;

/* Callbacks. Each one runs on the thread that called open(), from the host's message loop
   or from run(), never inside open() itself. The test on_trace is the exception: it may also
   run inside open(), cookies() and forget(), and an open() made from such an on_trace answers
   BUSY. An open() that fails calls no callback, on_trace included, and neither does a run()
   that fails before its session opens. The pointers a callback receives live only for that
   call.
   - One session's callbacks never overlap: each runs only after the previous one returned.
   - A callback never runs a nested event loop or shows a modal dialog. To show UI, the host
     posts it to its own loop and returns.
   - on_open is the first callback of a session. run() calls it after its open() returns and
     before it starts pumping, so its caller always has the id. After a plain open(), it
     comes at the first pump.
   - A session starts ending when its harvest starts (Done, its close button, or a
     close(HARVEST) taken from the queue), or when it is discarded or its browser dies. The
     backend hides its window at once, collects the cookies, then destroys the window and,
     if this was the parent's last session, enables the parent again, unless a window the
     backend does not own (a host dialog) is open on that parent. Then the end sequence
     runs: on_page, on_info, on_cookie, on_finished,
     with no pumping between them. Cookies are collected before any is delivered, so a
     session ending DISCARDED or BROWSER_GONE delivers no on_cookie at all. A close() made
     once a session started ending does nothing.
   - A harvest, and a harvest waiting for a wipe of its profile, that has not finished after
     HTS_BL_HARVEST_MAX_MS ends the session as BROWSER_GONE.
   - Every session gets exactly one on_finished, and no callback of it runs afterwards. run()
     returns after its on_finished.
   - A session ends once its on_finished starts. From then on, calls with its id answer
     HTS_BL_RESULT_NO_SESSION, and close() does nothing.
   - After on_finished returns, the backend touches neither the parent nor anything parented
     to it.
   - on_info reports "tls-error" and "renderer-crash" when they happen, and "user-agent",
     "final-url" and "window-size" at the end. "final-url" is the request's url when no page
     loaded, or "" without one. After BROWSER_GONE it reports only the keys the backend still
     knows, so "user-agent" and "window-size" may be absent. */

/* Returning zero takes no more cookies. */
typedef int32_t(HTS_BL_CALL *hts_browser_login_cookie_fn)(void *ctx,
                                                         const hts_browser_login_cookie *cookie);
/* The scheme, host and port of one http or https site that answered, once each, in order.
   Redirects count where the engine reports them. Returning zero takes no more. */
typedef int32_t(HTS_BL_CALL *hts_browser_login_page_fn)(void *ctx, const char *site);
/* Keys: "user-agent", "final-url", "window-size" ("WIDTHxHEIGHT"), "tls-error"
   ("HOST REASON"), "renderer-crash". A host ignores keys it does not know. */
typedef void(HTS_BL_CALL *hts_browser_login_info_fn)(void *ctx, const char *key,
                                                     const char *value);
/* The host never gets the login window. Its own dialogs are parented to request.parent. */
typedef void(HTS_BL_CALL *hts_browser_login_event_fn)(void *ctx, hts_browser_login_id id);
/* Called before Clear wipes the profile, with every cookie the profile holds then: an array
   of COUNT pointers, so the stride does not depend on the cookie's size. */
typedef void(HTS_BL_CALL *hts_browser_login_clear_fn)(
    void *ctx, hts_browser_login_id id, const hts_browser_login_cookie *const *cookies,
    size_t count);
/* The last callback of a session, with an HTS_BL_RESULT_* code. */
typedef void(HTS_BL_CALL *hts_browser_login_finished_fn)(void *ctx, hts_browser_login_id id,
                                                         int32_t result);

/* open() copies the whole request, the texts table and every string included, so the host
   may free them once open() returns. */
typedef struct hts_browser_login_request {
  uint32_t size;        /* ABI 1 size: through on_finished */
  int32_t profile_mode; /* HTS_BL_PROFILE_* */
  void *parent;         /* native parent window, or NULL. It must be a live window when open()
                           or run() is called */
  const char *url;      /* first page, or NULL for a blank one */
  const char *profile;  /* KEEP and FRESH: a folder. MEMORY: a name. NULL: the backend's own,
                           ONE shared default per backend, so two NULL sessions share cookies */
  int32_t width;        /* initial size of the web view, in logical pixels, 0 for default */
  int32_t height;
  const char *const *texts; /* HTS_BL_TEXT_* table, translated by the host, or NULL */
  size_t text_count;
  void *ctx; /* passed to every callback; must stay valid until on_finished returns */
  hts_browser_login_event_fn on_open;        /* the window shows, with its id: this is how a
                                                run() caller learns it. May be NULL */
  hts_browser_login_event_fn on_help;        /* NULL hides the Help button */
  hts_browser_login_clear_fn on_clear;       /* may be NULL */
  hts_browser_login_page_fn on_page;         /* may be NULL */
  hts_browser_login_info_fn on_info;         /* may be NULL */
  hts_browser_login_cookie_fn on_cookie;     /* may be NULL */
  hts_browser_login_finished_fn on_finished; /* required: NULL is BAD_REQUEST */
} hts_browser_login_request;

typedef struct hts_browser_login_api {
  uint32_t size; /* ABI 1 size: through forget */
  uint32_t abi;  /* the host refuses the table unless this equals the ABI it asked for */
  /* Returns 1 when a browser runtime is installed, else 0. VERSION, when not NULL, takes the
     runtime's version, cut to fit. */
  int32_t(HTS_BL_CALL *available)(char *version, size_t version_size);
  /* Opens a window and returns its id at once, or returns 0 with *RESULT set. RESULT may be
     NULL. While any session is open on a parent, that parent stays disabled. During a
     forget() of the same profile, it answers RESULT_BUSY. */
  hts_browser_login_id(HTS_BL_CALL *open)(const hts_browser_login_request *request,
                                          int32_t *result);
  /* open(), then a local message loop until on_finished has returned. Returns the result. */
  int32_t(HTS_BL_CALL *run)(const hts_browser_login_request *request);
  /* Asks a session to end, from any thread. It posts and never blocks, and the session ends
     later through on_finished. MODE: HTS_BL_CLOSE_*. An unknown MODE ends the session with
     no harvest, and on_finished reports BAD_REQUEST. An ended id is a no-op. The host
     closes every session and waits for its on_finished before it destroys request.parent. */
  void(HTS_BL_CALL *close)(hts_browser_login_id id, int32_t mode);
  /* Hands every cookie of PROFILE (NULL: the shared default, as in open()) to ON_COOKIE
     with no window. A MEMORY profile has cookies only until forget(). Returns OK (also for
     a profile with no cookies), UNSUPPORTED (this backend cannot read a closed KEEP folder,
     for example Qt), BUSY, NO_RUNTIME,
     NO_BROWSER (also when the read takes longer than HTS_BL_HARVEST_MAX_MS) or BAD_REQUEST.
     No on_cookie runs after cookies() returns, whatever the result. */
  int32_t(HTS_BL_CALL *cookies)(const char *profile, int32_t profile_mode,
                                hts_browser_login_cookie_fn on_cookie, void *ctx);
  /* PROFILE NULL means the shared default, as in open(). Ends every session on PROFILE as
     DISCARDED, except sessions already ending, which keep their own result: a session
     counts as ending once its harvest has started, as defined above; a close() still in the
     queue does not count. forget() never returns before
     every session on PROFILE has returned from on_finished, which the harvest bound limits.
     Then it drops the profile's login data and deletes its folder, waiting at most WAIT_MS
     for the browser to let go of the folder. Returns OK, BUSY, BAD_REQUEST, or DEFERRED
     when the folder was still locked. A loaded DLL then deletes it the next time it is
     loaded, before it serves any call. An in-process backend, which has no next load,
     retries at the next open() or forget() of that folder. A delete that hits a lock again
     is retried at the next such point. Until the folder is gone, open() on it answers BUSY.
     For MEMORY, the login data is gone either way; DEFERRED then only concerns the
     browser's own folder, which holds no login data. */
  int32_t(HTS_BL_CALL *forget)(const char *profile, int32_t profile_mode, uint32_t wait_ms);
} hts_browser_login_api;

#define HTS_BL_COOKIE_SIZE_1 (offsetof(hts_browser_login_cookie, reserved) + sizeof(int32_t))
#define HTS_BL_REQUEST_SIZE_1 \
  (offsetof(hts_browser_login_request, on_finished) + sizeof(hts_browser_login_finished_fn))
#define HTS_BL_API_SIZE_1 (offsetof(hts_browser_login_api, forget) + sizeof(void (*)(void)))

/* The entry point. Returns the backend's table for ABI, or NULL when it does not serve that
   ABI. The table lives as long as the backend stays loaded. A loadable backend defines and
   exports
     const hts_browser_login_api *HTS_BL_CALL hts_browser_login_get(uint32_t abi);
   An in-process backend keeps its symbols static and hands the table over directly. */
typedef const hts_browser_login_api *(HTS_BL_CALL *hts_browser_login_get_fn)(uint32_t abi);

#ifdef __cplusplus
}
#endif

/* clang-format on */
#endif
