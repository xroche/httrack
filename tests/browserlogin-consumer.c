/* A backend and a host of htsbrowserlogin.h, in the subset C and C++ share.
   Compiled as both by 3121; each prints its struct layout for the test to
   compare. */

#include <stdio.h>
#include <string.h>

#include <htsbrowserlogin.h>

#ifdef __cplusplus
#define BL_EXTERN extern "C"
#else
#define BL_EXTERN
#endif

static const char *trace[16];
static int trace_count = 0;

static void note(const char *what) {
  if (trace_count < 16)
    trace[trace_count++] = what;
}

static int32_t HTS_BL_CALL be_available(char *version, size_t version_size) {
  if (version != NULL && version_size > 0)
    version[0] = '\0';
  return 1;
}

static void HTS_BL_CALL be_close(hts_browser_login_id id, int32_t mode) {
  (void) id;
  (void) mode;
}

/* One fake session, ended at once as Done, in the documented callback order. */
static int32_t HTS_BL_CALL be_run(const hts_browser_login_request *req) {
  const hts_browser_login_id id = 1;
  hts_browser_login_cookie c;

  if (req->size < HTS_BL_REQUEST_SIZE_1 || req->on_finished == NULL)
    return HTS_BL_RESULT_BAD_REQUEST;
  memset(&c, 0, sizeof(c));
  c.size = sizeof(c);
  c.name = "sid";
  c.value = "1";
  c.domain = "localhost";
  c.path = "/";
  c.expires = -1;
  c.http_only = 1;
  c.host_only = 1;
  c.same_site = HTS_BL_SAMESITE_LAX;
  if (req->on_open != NULL)
    req->on_open(req->ctx, id);
  if (req->on_page != NULL)
    (void) req->on_page(req->ctx, "https://localhost:1");
  if (req->on_info != NULL)
    req->on_info(req->ctx, "final-url", "https://localhost:1/protected");
  if (req->on_cookie != NULL)
    (void) req->on_cookie(req->ctx, &c);
  req->on_finished(req->ctx, id, HTS_BL_RESULT_DONE_BUTTON);
  return HTS_BL_RESULT_DONE_BUTTON;
}

static hts_browser_login_id HTS_BL_CALL
be_open(const hts_browser_login_request *req, int32_t *result) {
  const int32_t r = be_run(req);

  if (result != NULL)
    *result = r;
  return 0;
}

static int32_t HTS_BL_CALL be_cookies(const char *profile, int32_t profile_mode,
                                      hts_browser_login_cookie_fn on_cookie,
                                      void *ctx) {
  (void) profile;
  (void) profile_mode;
  (void) on_cookie;
  (void) ctx;
  return HTS_BL_RESULT_OK;
}

static int32_t HTS_BL_CALL be_forget(const char *profile, int32_t profile_mode,
                                     uint32_t wait_ms) {
  (void) profile;
  (void) profile_mode;
  (void) wait_ms;
  return HTS_BL_RESULT_OK;
}

static hts_browser_login_api backend;

BL_EXTERN const hts_browser_login_api *HTS_BL_CALL
hts_browser_login_get(uint32_t abi);

BL_EXTERN const hts_browser_login_api *HTS_BL_CALL
hts_browser_login_get(uint32_t abi) {
  if (abi != HTS_BROWSER_LOGIN_ABI)
    return NULL;
  memset(&backend, 0, sizeof(backend));
  backend.size = sizeof(backend);
  backend.abi = HTS_BROWSER_LOGIN_ABI;
  backend.available = be_available;
  backend.open = be_open;
  backend.run = be_run;
  backend.close = be_close;
  backend.cookies = be_cookies;
  backend.forget = be_forget;
  return &backend;
}

static void HTS_BL_CALL host_open(void *ctx, hts_browser_login_id id) {
  (void) ctx;
  note(id != 0 ? "open" : "bad-open");
}

static int32_t HTS_BL_CALL host_page(void *ctx, const char *site) {
  (void) ctx;
  (void) site;
  note("page");
  return 1;
}

static void HTS_BL_CALL host_info(void *ctx, const char *key,
                                  const char *value) {
  (void) ctx;
  (void) key;
  (void) value;
  note("info");
}

static int32_t HTS_BL_CALL host_cookie(void *ctx,
                                       const hts_browser_login_cookie *c) {
  (void) ctx;
  note(HTS_BL_HAS(c, hts_browser_login_cookie, same_site) && c->http_only &&
               c->expires == -1
           ? "cookie"
           : "bad-cookie");
  return 1;
}

static void HTS_BL_CALL host_finished(void *ctx, hts_browser_login_id id,
                                      int32_t result) {
  (void) ctx;
  note(id != 0 && result == HTS_BL_RESULT_DONE_BUTTON ? "finished"
                                                      : "bad-finish");
}

#define LAYOUT(type, field)                                                    \
  printf(#type "." #field " %lu\n", (unsigned long) offsetof(type, field))
#define SIZE(type, size1)                                                      \
  printf("sizeof." #type " %lu %s\n", (unsigned long) sizeof(type),            \
         sizeof(type) == (size1) ? "unpadded" : "padded")

int main(void) {
  /* The entry point must fit the type a host loads it as. */
  const hts_browser_login_get_fn get = hts_browser_login_get;
  const hts_browser_login_api *api;
  const char *const texts[] = {"Title"};
  hts_browser_login_request req;
  int i;

  if (get(HTS_BROWSER_LOGIN_ABI + 1) != NULL) {
    fprintf(stderr, "served an unknown ABI\n");
    return 1;
  }
  api = get(HTS_BROWSER_LOGIN_ABI);
  if (api == NULL || !HTS_BL_HAS(api, hts_browser_login_api, forget) ||
      api->abi != HTS_BROWSER_LOGIN_ABI) {
    fprintf(stderr, "no table for ABI %d\n", HTS_BROWSER_LOGIN_ABI);
    return 1;
  }
  memset(&req, 0, sizeof(req));
  req.size = sizeof(req);
  req.url = "https://localhost:1/protected";
  req.profile_mode = HTS_BL_PROFILE_MEMORY;
  req.texts = texts;
  req.text_count = sizeof(texts) / sizeof(texts[0]);
  req.on_open = host_open;
  req.on_page = host_page;
  req.on_info = host_info;
  req.on_cookie = host_cookie;
  req.on_finished = host_finished;
  if (api->run(&req) != HTS_BL_RESULT_DONE_BUTTON) {
    fprintf(stderr, "run() did not end as Done\n");
    return 1;
  }
  for (i = 0; i < trace_count; i++)
    printf("trace %s\n", trace[i]);

  SIZE(hts_browser_login_cookie, HTS_BL_COOKIE_SIZE_1);
  SIZE(hts_browser_login_request, HTS_BL_REQUEST_SIZE_1);
  SIZE(hts_browser_login_api, HTS_BL_API_SIZE_1);
  LAYOUT(hts_browser_login_cookie, secure);
  LAYOUT(hts_browser_login_cookie, expires);
  LAYOUT(hts_browser_login_cookie, name);
  LAYOUT(hts_browser_login_cookie, reserved);
  LAYOUT(hts_browser_login_request, parent);
  LAYOUT(hts_browser_login_request, text_count);
  LAYOUT(hts_browser_login_request, ctx);
  LAYOUT(hts_browser_login_request, on_finished);
  LAYOUT(hts_browser_login_api, available);
  LAYOUT(hts_browser_login_api, forget);
  return 0;
}
