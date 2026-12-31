# Spec coverage of the conformance suite

Each row is one rule of the browser login spec (httrack-works `httraqt/browser-login-api.md` at 060477f). It names the suite cases that check the rule, and the mutants of `blfake.c` that break it. A mutant name says the defect the fake plants. `3125_browser-login-conformance.test` runs every mutant listed here and fails when one is missing from its table.

## Results of each call

| Rule | Cases | Mutants |
|---|---|---|
| open() returns an id, or 0 with *result set; result may be NULL | bad-request | `null-result-ok` |
| open() with a size below SIZE_1: BAD_REQUEST | bad-request | `bad-request-accepts-small` |
| open() or run() with an unknown profile_mode: BAD_REQUEST | bad-request | `mode7-ok`, `mode-neg-ok` |
| open() with no on_finished: BAD_REQUEST | bad-request | `null-finished-ok` |
| A refused open() or run() calls no on_trace during the call | bad-request, force-absent, forget-live, forget-live-keep, reentrancy | `refused-open-traces` |
| A refused open() or run() calls no callback, BUSY included, during the call or at any later time | bad-request, big-request, reentrancy, forget-live, force-absent, runtime-absent | `failed-open-finishes`, `busy-calls-finished`, `trace-busy-finishes`, `r4-busy-finish-late`, `r4-absent-finish-late`, `r5-busy-run-anyway`, `r5-refused-onopen`, `r5-refused-info`, `r5-refused-cookie-late`, `r5-refused-help-late` |
| A request larger than SIZE_1 is accepted | big-request | `request-size-exact` |
| A NULL url opens a blank page | big-request | `blank-refused` |
| open() copies the request, its strings and its texts table | request | `request-not-copied`, `texts-refused` |
| Every callback but on_finished may be NULL | request | `optional-callbacks-required` |
| A NULL profile is one shared default: two sessions share its cookies | default-profile | `null-profile-refused` |
| open() under force_absent: NO_RUNTIME | force-absent | `absent-nobrowser`, `force-absent-ignored` |
| run() refused by its open() returns that result | force-absent | `run-refused-none` |
| open() during a forget() of the same profile: BUSY | forget-live | `open-during-forget` |
| open() of another profile during a forget() opens a session | forget-live, forget-live-keep | `open-busy-any-forget`, `open-after-forget-busy` |
| Ids are never reused, and 0 is never a session | done | `ids-reused` |
| run() returns the result on_finished got | done | `run-result` |
| close(HARVEST) ends as DONE_HOST with cookies | host-close | `harvest-as-discard`, `host-close-no-harvest` |
| close(DISCARD) ends as DISCARDED | discard | `discard-as-host` |
| close() with an unknown mode ends as BAD_REQUEST, with no cookie | close-unknown-mode | `close-unknown-discards`, `close-unknown-harvests` |
| close() once a session started ending does nothing | done | `close-while-ending-drops` |
| close() before on_open still ends the session as DISCARDED | early-close | `early-close-lost` |
| close() ends only the session it names | reentrancy, two-sessions | `close-wrong-id`, `close-zero-kills-all` |
| cookies() hands over every cookie, with every field | memory | `cookies-only-sid`, `cookies-stripped` |
| cookies() of a KEEP folder hands over its persistent cookie with every field | keep | `cookies-keep-stripped` |
| cookies() of a profile with no cookies: OK | memory | `cookies-empty-refused` |
| cookies() with no on_cookie or an unknown mode: BAD_REQUEST | bad-request | `cookies-null-cb`, `cookies-mode7` |
| cookies() with no runtime: NO_RUNTIME | force-absent, runtime-absent | `cookies-no-runtime`, `cookies-env-absent-ok` |
| cookies() of a live MEMORY profile answers OK, not NO_BROWSER | memory | `cookies-nobrowser` |
| cookies() may answer UNSUPPORTED only for a closed KEEP folder, in the engine rows that allow it | keep, fresh | `cookies-keep-unsupported` |
| cookies(NULL) reads the shared default profile | default-profile | `cookies-null-refused` |
| cookies() skips expired cookies | expired | `cookies-expired` |
| No on_cookie of cookies() runs after it returns, whatever the result | memory, keep, force-absent, runtime-absent | `cookies-after-return`, `refcookies-absent-late` |
| A refused cookies() calls no on_cookie while it runs | bad-request, reentrancy, two-sessions, force-absent | `refcookies-inline` |
| on_cookie of cookies() runs on the calling thread | memory | `cookies-off-thread` |
| on_cookie of cookies() answering 0 takes no more | memory | `cookies-budget-ignored` |
| forget() ends every live session of the profile as DISCARDED, and returns after their on_finished | forget-live, forget-live-keep, two-sessions | `forget-ignores-live`, `forget-ignores-live-keep`, `forget-harvests`, `forget-first-session-only`, `forget-keep-noop` |
| A queued close() does not make a session ending: forget() discards it | queued-close | `forget-honours-queued-close` |
| forget() of MEMORY drops every cookie and the storage | memory | `forget-memory-only-sid`, `forget-memory-keeps-storage`, `forget-memory-noop` |
| forget() deletes a KEEP folder | keep | `forget-keeps-folder` |
| After DEFERRED, open() on that folder answers BUSY until it is gone | keep | `deferred-liar` |
| forget() answers OK, BUSY, BAD_REQUEST or DEFERRED | done, bad-request | `forget-bad-result`, `forget-mode7` |
| forget() leaves other profiles alone | memory | `forget-all-memory` |
| forget(NULL) acts on the shared default profile, for MEMORY and KEEP | default-profile | `forget-null-noop`, `forget-null-keep-noop` |
| available() cuts the version to fit, and writes no byte past it, none into a 0-byte buffer | available | `version-overflow`, `available-cut-refused`, `version-empty`, `version-size0-written` |
| A missing runtime: available() 0 and open() NO_RUNTIME, or 1 and NO_BROWSER on Qt | runtime-absent | `runtime-env-ignored`, `runtime-dir-exists-only`, `absent-available-ok`, `absent-nobrowser` |
| force_absent lasts only until the next configure() | force-absent | `absent-sticky` |

## Reentrancy table

| Cell | Cases | Mutants |
|---|---|---|
| available() inside a callback, and from another thread | reentrancy, available | `available-in-callback-0`, `available-off-thread-0` |
| open() inside a callback is allowed, end callbacks included | reentrancy, forget-live | `open-in-callback-refused`, `open-busy-in-end-callback` |
| The new session's callbacks start after that callback returns | reentrancy | `open-inline-callback` |
| open() from an on_trace inside open() or forget(): BUSY | reentrancy, forget-live | `trace-open-ok` |
| run(), cookies(), forget(), configure() and screenshot() inside on_trace: BUSY, OPEN or navigation | reentrancy | `busy-not-in-trace`, `r4-busy-trace-open-only` |
| close() inside a callback takes effect after it returns | big-request | `close-inline` |
| close() from another thread posts and never blocks | host-close | `close-sync`, `close-blocks` |
| run(), cookies(), forget() inside a callback: BUSY | reentrancy, two-sessions | `run-not-busy`, `no-busy`, `forget-not-busy`, `busy-only-on-open` |
| configure() inside a callback: BUSY | reentrancy | `configure-not-busy` |
| screenshot() inside a callback: BUSY | reentrancy | `screenshot-not-busy` |
| crash_renderer() and storage() inside a callback are allowed | reentrancy, renderer-crash | `crash-refused`, `storage-busy-in-callback` |
| A call marked "no" from another thread | | untestable here: the spec leaves it undefined, so no answer is wrong |
| A pumping call made while another pumps: BUSY | | untestable here: the suite has no host event that fires during a pump |
| A host window message during the end sequence counts as a callback | | untestable here: the fake has no parent window |
| open() from an on_trace inside cookies(): BUSY | | untestable here: the fake traces nothing during cookies() |

## Callbacks and the session end

| Rule | Cases | Mutants |
|---|---|---|
| Every callback runs on the thread that called open() | browser-gone | `gone-thread` |
| on_open is the first callback, and a plain open() gets it at the first pump | big-request, forget-live | `info-before-open`, `open-needs-run` |
| Exactly one on_finished per session, with the session's id, and no callback or trace after it, at any later time, while another session lives too | big-request, done, expired, reentrancy | `double-finish`, `double-finish-discard`, `double-finish-late`, `info-after-finish`, `finished-wrong-id`, `trace-after-finished`, `trace-late-far`, `trace-ended-at-open`, `r7-ctx-reuse-info`, `r7-ctx-reuse-page`, `r7-ctx-reuse-cookie` |
| No pumping between the end callbacks: no other session's event comes inside them | end-no-pump | `end-pumps-others` |
| The end order: on_page, on_info, on_cookie, on_finished | done | `end-order` |
| on_finished never gets RESULT_NONE | big-request | `result-none` |
| DISCARDED delivers no on_cookie | discard | `discard-delivers-cookies` |
| A dead browser ends the session as BROWSER_GONE, with no cookie and a CLOSE trace | browser-gone | `gone-as-discard`, `gone-delivers-cookies`, `no-close-trace-gone`, `no-child` |
| After its on_finished, calls with the id answer NO_SESSION | host-close | `crash-ended-ok`, `screenshot-ended-ok` |
| on_info reports user-agent, final-url and window-size at the end. If no page loaded, final-url is the request url, or "" if the request had none | big-request, done, window, expired, http-to-https, reentrancy, configure | `info-ua`, `info-only-done`, `final-url-empty`, `final-url-first`, `final-url-only-done-button`, `final-url-first-unless-done`, `final-url-omitted-when-empty`, `final-url-about-blank`, `winsize-ignored` |
| on_info reports tls-error only when one happens | big-request | `spurious-tls-error` |
| A renderer crash keeps the window, reports renderer-crash, and Done still harvests | renderer-crash | `crash-ends`, `crash-no-info` |
| on_page reports each site that answered, once, in order, with the redirects | done, cross-origin, window, popup | `no-pages`, `page-twice`, `page-reversed`, `page-extra`, `page-first-only`, `pages-only-done-button` |
| on_page or on_cookie answering 0 takes no more, at any page or cookie | takes-no-more | `page-budget-ignored`, `page-budget-first-only`, `cookie-budget-ignored`, `cookie-budget-first-only` |
| Done ends as DONE_BUTTON, the close button as DONE_WINDOW, both harvest | done, window | `done-as-host`, `window-as-done`, `partial-harvest` |
| done_url_prefix matches any page that starts with it | done | `done-prefix-exact` |
| Each cookie field matches what the server set | done | `cookie-size`, `cookie-value`, `cookie-path`, `flags-flip`, `expires-hour`, `expires-ms`, `expires-session-zero`, `domain-others`, `hostonly-others`, `host-only-zero`, `samesite-strict`, `samesite-swap`, `samesite-unknown`, `cookie-reserved` |
| The harvest has each live cookie once and nothing else, with the newest values | done, logout, expired, expire | `extra-cookie`, `cookie-flood`, `ignores-deletion`, `harvest-expired`, `stale-jar`, `stale-jar-except-sid` |
| A cookie stays on its own origin | cross-origin | `cookie-any-host` |
| The window size is the request's width and height, unless configure() fixes one | window-size, big-request | `req-size-ignored`, `winsize-ignored` |

## Popups

These rows come from the popup rule of httrack-works commit 1054099, which says: "The first address must be http or https with a host, or blank. [...] Any other first address opens nothing." The cases load `/popup`, a sign-in page modelled on msal-browser's loginPopup. The Qt row skips the popup case until its backend reports the pages of its popups. WebView2 and WKWebView run it.

| Rule | Cases | Mutants |
|---|---|---|
| A popup opens in a window of its own, and its blank first address may be set later | popup | `popup-never-opens`, `popup-same-window` |
| An https first address opens and loads | popup | `popup-refuses-https` |
| The page keeps `window.opener`, so the popup's postMessage reaches it | popup | `popup-ignores-message` |
| `window.close()` in a popup closes only that popup, and the opener sees it closed. A popup that does not call it stays open until the host closes the session, even 3 s after its load, blank or https | popup | `popup-close-ends`, `popup-close-ends-stay`, `popup-close-ignored`, `popup-same-window`, `r7-late-close`, `r8-blank-late-close` |
| A session whose popup matched done-prefix still ends as DONE_HOST when the host closes it, and does not end on its own 2.5 s after the popup's load | popup | `popup-done-prefix-late`, `r8-late-done-slow`, `r8-self-done-host` |
| A popup runs on the session's profile: it sends the cookies the profile holds, and its own cookies are in the harvest under its host | popup | `popup-no-cookies`, `popup-own-jar`, `popup-own-jar-https`, `popup-cookie-host`, `popup-cookie-both` |
| A popup's sites go into on_page, the final page of a popup that stays and those of a javascript: popup that loaded a page included. On an engine that reports redirect sites, a popup's redirect site is included too | popup, popup-refused | `popup-no-pages`, `popup-js-no-pages`, `r6-pages-on-close`, `r7-popup-no-redirect-site` |
| A popup emits no NAV trace, under the session's id or any other, id 0 included, even when it lands on the opener's host | popup, popup-refused | `popup-nav-trace`, `popup-trace-blank`, `popup-trace-new-id`, `popup-trace-id0`, `r5-blank-url-id0`, `r5-refused-id0`, `popup-trace-opener`, `popup-trace-main-path`, `popup-trace-same-host`, `popup-js-nav-trace`, `popup-same-window` |
| A popup is no session of its own: the session has one OPEN trace and at most one CLOSE, and no other id, id 0 included, has either | popup | `popup-extra-open`, `popup-extra-close`, `r4-open-new-id`, `r4-open-id0` |
| A popup never changes final-url, even when its load or its `window.close()` is the session's last | popup | `popup-final-url`, `popup-final-url-https`, `popup-close-final-url` |
| done-prefix and automation do not apply to a popup, even one on the opener's host, reached by a redirect or directly, blank or https, and even 700 ms after its load | popup | `r6-late-done`, `popup-done-prefix`, `popup-done-prefix-https`, `popup-done-prefix-same-host`, `r4-done-prefix-direct`, `r5-https-redirect`, `r5-https-direct`, `popup-automation`, `popup-automation-https`, `r4-automation-home`, `r5-automation-home-path` |
| A popup that lands on its opener's host stays open | popup | `r5-close-on-home` |
| The session's end closes its popups, so their pages stop polling, even at 1 Hz, blank or https | popup | `r5-popup-outlives`, `r7-slow-outlive`, `r8-blank-slow-outlive` |
| A data: or blob: first address opens nothing, so its script neither loads a page nor posts to the opener | popup-refused | `popup-loads-data`, `popup-data-posts`, `popup-loads-blob` |
| A javascript: first address gives a hidden popup | popup-refused, a NOTE only | `popup-runs-javascript`: the rule lets a hidden popup load a page, so the suite only notes it |

## Profile modes

| Rule | Cases | Mutants |
|---|---|---|
| KEEP keeps cookies and storage in the named folder | keep | `keep-forgets-cookies`, `keep-drops-storage`, `keep-not-on-disk`, `cookies-keep-empty` |
| FRESH empties the profile before the window opens | fresh | `fresh-keeps-cookies`, `fresh-keeps-persist`, `fresh-keeps-storage` |
| FRESH and forget() of one profile leave a MEMORY profile alone | fresh, memory | `fresh-wipes-memory`, `forget-all-memory` |
| MEMORY writes no login value to disk, during the session, after it or at forget() | memory | `memory-writes-disk`, `memory-cwd`, `memory-runtime-dir`, `memory-disk-at-forget`, `memory-transient-file`, `memory-in-var-tmp`, `r7-big-leak`, `r8-tail-leak`, `r8-deep-leak` |
| Two MEMORY names are two profiles | done, memory | `memory-shared` |
| A second session on a live profile opens, MEMORY or KEEP | two-sessions, keep | `open-shared-profile-refused`, `open-shared-keep-refused` |

## Test table and ABI

| Rule | Cases | Mutants |
|---|---|---|
| The entry points serve ABI 1 only | abi | `any-abi`, `test-entry-any-abi`, `api-null`, `test-null` |
| A table's abi and size match ABI 1 | abi | `api-bad`, `test-bad`, `api-size-small`, `test-api-size-small` |
| configure() copies its config, checks its size, and NULL restores the defaults | configure, big-request | `configure-not-copied`, `configure-null-keeps`, `configure-keeps-trace`, `configure-small-accepted`, `configure-size-exact` |
| configure() applies accept_language and user_agent | accept-language, done | `lang-ignored`, `lang-unsupported`, `configure-lang-bad`, `ua-ignored` |
| storage(): "" for MEMORY, the folder for KEEP, TOO_SMALL with nothing written | memory, keep, too-small | `storage-memory-folder`, `storage-nowhere`, `too-small-truncates`, `storage-overflow` |
| screenshot() writes a PNG of a live session | screenshot | `screenshot-fails`, `screenshot-garbage` |
| UNSUPPORTED only in the engine's row of allowed skips | host-close, reentrancy | `unsupported-crash`, `unsupported-shot`, `unsupported-storage` |
| Traces: OPEN, NAV_START, NAV_DONE with a status, COOKIE, PROFILE_CREATED, PROFILE_DESTROYED, RENDERER_CRASH | big-request, done, renderer-crash | `no-open-trace`, `no-nav-start-trace`, `nav-status-0`, `no-cookie-trace`, `no-created-trace`, `no-destroyed-trace`, `crash-no-trace` |

## Not tested here

| Rule | Why |
|---|---|
| Clear, on_clear, on_help, Go, Enter and the address bar | untestable here: nothing can press a button of the fake |
| A popup shows only once an http or https page starts loading in it, and Clear closes it | untestable here: no hook sees a popup window, and nothing can press Clear |
| A popup whose first address is on the opener's host | not tested: every popup case starts on the other host |
| A session that ends by DONE_BUTTON closes its live popup | not tested: only the host's close ends a session while its popup lives |
| An ignored `window.close()` in a popup, on an engine without site isolation | not tested: there `w.closed` can turn true before the popup closes |
| A file: first address opens nothing | untestable here: a browser refuses a file: load from a web page itself, so a backend that allowed it would still pass |
| An http first address without a host opens nothing | untestable here: a page cannot write one, because the URL parser reads the first path segment of http:///x as its host, and refuses a bare http: |
| The TLS error page and its tls-error on_info | untestable here: the backend pins the test certificate, so no TLS error can happen |
| The parent stays disabled, and is enabled again after the last session | untestable here: the fake has no parent window |
| The texts table is shown | untestable here: the fake shows nothing |
| A harvest or cookies() past HTS_BL_HARVEST_MAX_MS | untestable here: it needs a stall of 10 s in every run |
| NO_WINDOW, NO_BROWSER at open(), NO_APARTMENT | untestable here: no fault can be injected into a real engine |
| A DEFERRED folder is deleted at the next load | untestable here: the fake never holds a lock on a folder |
| automation_script | every automated case relies on it, but a mutant that ignores it waits 15 s per session |
| A MEMORY value written outside the scratch tree, /tmp and /var/tmp | untestable here: the scan cannot read the whole disk; it reads /tmp and /var/tmp five levels down, below the first level only into folders changed during the run (so a new file two levels under an older folder, such as a reused browser profile, is missed), only files written during the run, and only the first and last 8 MiB of each |
| Where WKWebView keeps a KEEP profile | a recorded difference of that backend, not a rule for every backend |
| The host's duties, its teardown, and the ABI 4 loader | rules for the host, not the backend |
