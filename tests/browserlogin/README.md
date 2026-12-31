# Browser-login test server

`blserver.py` is a local login site for the browser-login conformance tests (Python 3 stdlib only). Start it with `python3 blserver.py [--port 0] [--tls-port 0] [--host 127.0.0.1] [--ready-file PATH]`. Port 0 picks a free port. When both ports listen, the server writes one JSON line to stdout and to the ready file. The line has `http`, `https`, `http_localhost`, `https_localhost`, `http_bl` and `https_bl` (host `app.bl.localhost`), both ports, `cert`, `cert_sha256`, `spki_sha256`, `automation_script`, `user`, `password`, `pid` and `number_probe` (1.5, which the suite must read back in any locale). The server stops on `GET /quit` or when it is killed.

Endpoints (each works over HTTP and HTTPS, and one session is valid on both):

- `GET /login[?next=/path][&scenario=...]`: the form, with ids `login` (form), `user`, `pass` and `go` (submit). The form sends the scenario on with the login.
- `POST /login`: with `user=alice&pass=secret`, it sets the cookies below and sends 302 to `next` (default `/protected`). A wrong password shows the form again with `LOGIN-FAILED`.
- Scenarios, comma-separated, for that login only (an unknown one gives 400): `slow` delays the form and the login by 2 seconds. `fail` refuses every password. `nocookie` accepts the login but sets no cookie. `shortlived` (or `shortlived=N`, N from 1 to 60 seconds) also sets `shortlived=<random>; Path=/; Max-Age=1` (or N), and `issued` records its value as `shortlived`. `wall-after=N` ends the session after N protected pages, so the next one sends 302 to the login.
- `/protected`: 200 with `PROTECTED-OK` for a valid `sid`, else 302 to `/login?next=/protected`.
- `/wall/1` to `/wall/20`: each page has `WALL-OK-n` and links to the next one, behind the same login wall.
- `/expire`: ends every session on the server, so the next protected page sends 302 to the login. Use it to test re-login in the middle of a mirror.
- `/xorigin`: behind the login, it sends 302 to `/xorigin/away` on the other loopback host. `localhost` and 127.0.0.1 swap. That page sends 302 back to `/xorigin/home` on the first host. That page shows `XORIGIN-OK`. Log in on the first host only: its cookies must not reach the other one.
- `/to-https?next=/path`: over HTTP, 302 to the same host and path over HTTPS. Over HTTPS, 302 to `next`.
- `/storage`: shows `STORAGE-PRESENT`, `STORAGE-PARTIAL` or `STORAGE-EMPTY` with the marker values from localStorage and IndexedDB, in `<p id="storage">` and in the title, then reports them to `/storage/report`. `?set=1` first writes a new random marker, then goes to `/storage/saved`, the done URL of the suite's storage login. Load `?set=1`, Clear or restart, then load `/storage` to prove the storage was wiped.
- `/close-window`: a page whose script calls `window.close()`, so a backend ends the session as if its window's close button was pressed (`HTS_BL_RESULT_DONE_WINDOW`).
- `/popup?open=blank|https|data|blob|javascript[&stay=1[&close=1|&land=1|&land=direct]]`: a sign-in page modelled on msal-browser's loginPopup. `blank` opens `about:blank`, then points it at `/popup/auth` on the other loopback host. `https` opens that page at once. `data`, `blob` and `javascript` open a popup with that first address, whose script loads `/popup/leak`. The `data` and `blob` scripts post a token to the opener first. A token posted back makes the page load `/popup/redeem`, which logs in and sends 302 to `/popup/done?via=token`. With no token, the page loads `/popup/done?via=timeout` after 10 s (`blank`, `https`) or 3 s. With `stay=1`, the popup loads `/login?next=/popup/auth&popup=stay` instead, and the page never leaves. A `/login` with a `popup` parameter polls `/popup/alive` every 200 ms. With `close=1` too, the popup loads `/popup/close`, which closes it. With `land=1` too, the popup loads `/popup/bounce` on the other host, which sends 302 to `/login?next=/popup/landed&popup=land` on the page's host. With `land=direct`, the popup loads `/login?next=/popup/landed&popup=direct` at once, so automation.js would fill that form. With `stay=1`, the page also fetches `/popup/closed` once it sees the popup closed.
- `/popup/seed`: sets `popupseed` and sends 302 to `/popup/seeded`.
- `/popup/auth`: with a `popupseed` cookie from `/popup/seed`, it sets `popupck`, posts a new token to `window.opener`, then calls `window.close()`. Without one, it answers 403 `POPUP-NO-SEED`. `/popup/leak` does the same with no cookie needed.
- `/cookies`: JSON of the cookies the request carried.
- `/state`: JSON with the hits per path and the session and login counters. `issued` lists each login with its scheme, host, scenario, cookie values and `persist_expires` (epoch seconds). Each login has new random values. `cookie_header` has the raw Cookie header of the last request per path. `last_cookie_header` has the one of the last request, or null. It also has `storage_marker` and `storage_seen`. `/state`, `/log`, `/reset` and `/quit` do not change the last Cookie header.
- `/log`: every request in order, with method, path, `Host` header, scheme, cookie names, and the `User-Agent` and `Accept-Language` headers (null when absent).
- `/reset`, or `/state?reset=1` after it returns the state: clears sessions, counters, `issued`, the log and the markers.
- `/logout`: ends the sessions and deletes every cookie, with the Domain and Path it was set with.

Cookies, named by kind (all `Path=/`):

| Name | Attributes | Scheme |
|---|---|---|
| `sid` | session, HttpOnly, host-only, SameSite=Lax | both |
| `persist` | Max-Age=3600, reported in `persist_expires` | both |
| `domcookie` | Domain=request host, `bl.localhost` on a `*.bl.localhost` host (`--cookie-domain` overrides) | both |
| `strict` | SameSite=Strict | both |
| `jsvisible` | none: plain, visible to JavaScript | both |
| `nonesecure` | SameSite=None; Secure | HTTPS only |
| `secureonly` | Secure | HTTPS only |

**Use `localhost`, not 127.0.0.1.** A browser keeps an IP host's cookie as host-only, whatever its Domain says. On `localhost`, curl stores `domcookie` as a domain cookie (`.localhost`). Chromium (Qt WebEngine and WebView2) keeps it host-only, because `localhost` has no registrable domain. A test must therefore accept either `host_only` value for `domcookie` on `localhost`. To test `host_only=0` on Chromium, use `https_bl`: Chromium resolves `app.bl.localhost` to the loopback by itself, and `domcookie` gets `Domain=bl.localhost`. The certificate covers that name. The curl result is tested here, and the Chromium rule comes from its source (`GetCookieDomainWithString`). No browser has run it yet, and WebKit is unknown.

**TLS.** The stdlib cannot make a certificate, so `testcert.pem` and `testkey.pem` are committed. They are for tests only, and the key is public. They are self-signed for `localhost`, `bl.localhost`, `*.bl.localhost`, 127.0.0.1 and ::1, and valid until 2126. A backend in test mode pins the certificate rather than trusting it. The certificate SHA-256 is `69:D3:25:81:D2:69:4C:C5:9B:80:7F:F8:85:AE:F3:46:7B:40:D7:C2:4B:E4:BC:BE:EB:15:73:AE:6B:8F:BE:05`. The SPKI SHA-256 is `FGooYG9NI9JvlVV+9FnxoMpjdtsyZOOT3VUzNv9g5uk=`, for Chromium's `--ignore-certificate-errors-spki-list`. Do not add the certificate to the macOS trust store, because macOS refuses TLS certificates valid for more than 825 days. The files were made with this command:

    openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 36500 -subj /CN=localhost -addext "subjectAltName=DNS:localhost,DNS:bl.localhost,DNS:*.bl.localhost,IP:127.0.0.1,IP:::1" -addext "basicConstraints=critical,CA:FALSE" -addext extendedKeyUsage=serverAuth -keyout testkey.pem -out testcert.pem

## The conformance suite

`blsuite.c` checks a backend against this server. It is MIT and C99. It needs only libc, the OS's threads, sockets and folder calls, and the two browser-login headers (`htsbrowserlogin.h` and `htsbrowserlogin_test.h`). So a GUI can build it from its httrack clone. `blsuite.h` declares its one entry point.

**Running `blsuite`.** Start the server, make a scratch folder, and run the program from inside that folder:

    python3 blserver.py --ready-file /tmp/ready.json &
    mkdir -p "$S/home" "$S/tmp" ... && cd "$S"
    HOME="$S/home" TMPDIR="$S/tmp" XDG_CONFIG_HOME=... blsuite --ready /tmp/ready.json --scratch "$S" [--backend LIB --engine NAME] [--absent-leg]

`HOME`, `TMPDIR`, every `XDG_*` variable and the current folder must all point inside `--scratch`. On Windows, so must `LOCALAPPDATA`, `APPDATA`, `TMP`, `TEMP` and `USERPROFILE`. The suite scans that tree for login data that a MEMORY profile must not write. Without `--backend`, `blsuite` runs the built-in fake (POSIX only). `--backend` loads a library that exports `hts_browser_login_get` and `hts_browser_login_get_test`. `--engine` (`webview2`, `qt` or `wkwebview`) names the row of what that engine may skip. `--absent-leg` runs only the runtime-absent case. `--report-callback` sends the lines through `blsuite_options.report`, as a GUI does, and checks that the summary comes once and last. `--skip-case popup` leaves out the slow popup case and reports it as a NOTE. The program prints one line per FAIL, SKIP and NOTE, then a summary. It exits 0 when nothing failed, 1 otherwise and 2 on a setup error. `3125_browser-login-conformance.test` shows the full setup, and runs every mutant fake (`BLFAKE_MUTANT` in `blfake.c`).

**Calling it from a GUI.** A GUI whose backend lives in its own process compiles `blsuite.c` and calls, on its GUI thread:

    blsuite_options o = {.engine = "qt", .ready_file = ready, .scratch = scratch};
    int failures = blsuite_run(api, test_api, my_loop, my_ctx, &o);

`my_loop(ctx, done, arg, timeout_ms)` pumps the GUI's events until `done(arg)` returns nonzero or the time runs out, and returns the last `done(arg)`. Set `o.report` to get each result line instead of stdout. Then nothing is printed. The report gets every FAIL, SKIP and NOTE line, then one last call with the case `summary` and the verdict PASS or FAIL. Its strings live only for that call. The suite never calls it while it holds its own lock, so the report may pump the GUI's events. `blsuite_run` returns the failure count, or -1 when it cannot start.

`selftest.sh` (curl) and `selftest.py` (urllib, for Windows) check the server itself.
