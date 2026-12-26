# Browser-login test server

`blserver.py` is a local login site for the browser-login conformance tests (Python 3 stdlib only). Start it with `python3 blserver.py [--port 0] [--tls-port 0] [--host 127.0.0.1] [--ready-file PATH]`. Port 0 picks a free port. When both ports listen, the server writes one JSON line to stdout and to the ready file. The line has `http`, `https`, `http_localhost`, `https_localhost`, `http_bl` and `https_bl` (host `app.bl.localhost`), both ports, `cert`, `cert_sha256`, `spki_sha256`, `automation_script`, `user`, `password` and `pid`. The server stops on `GET /quit` or when it is killed.

Endpoints (each works over HTTP and HTTPS, and one session is valid on both):

- `GET /login[?next=/path][&scenario=...]`: the form, with ids `login` (form), `user`, `pass` and `go` (submit). The form sends the scenario on with the login.
- `POST /login`: with `user=alice&pass=secret`, it sets the cookies below and sends 302 to `next` (default `/protected`). A wrong password shows the form again with `LOGIN-FAILED`.
- Scenarios, comma-separated, for that login only (an unknown one gives 400): `slow` delays the form and the login by 2 seconds. `fail` refuses every password. `nocookie` accepts the login but sets no cookie. `wall-after=N` ends the session after N protected pages, so the next one sends 302 to the login.
- `/protected`: 200 with `PROTECTED-OK` for a valid `sid`, else 302 to `/login?next=/protected`.
- `/wall/1` to `/wall/20`: each page has `WALL-OK-n` and links to the next one, behind the same login wall.
- `/expire`: ends every session on the server, so the next protected page sends 302 to the login. Use it to test re-login in the middle of a mirror.
- `/xorigin`: behind the login, it sends 302 to `/xorigin/away` on the other loopback host. `localhost` and 127.0.0.1 swap. That page sends 302 back to `/xorigin/home` on the first host. That page shows `XORIGIN-OK`. Log in on the first host only: its cookies must not reach the other one.
- `/to-https?next=/path`: over HTTP, 302 to the same host and path over HTTPS. Over HTTPS, 302 to `next`.
- `/storage`: shows `STORAGE-PRESENT`, `STORAGE-PARTIAL` or `STORAGE-EMPTY` with the marker values from localStorage and IndexedDB, in `<p id="storage">` and in the title, then reports them to `/storage/report`. `?set=1` first writes a new random marker. Load `?set=1`, Clear or restart, then load `/storage` to prove the storage was wiped.
- `/close-window`: a page whose script calls `window.close()`, so a backend ends the session as if its window's close button was pressed (`HTS_BL_RESULT_DONE_WINDOW`).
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

**A conformance test** starts the server and reads the ready file. It then opens a session on `<https_localhost>/protected`, with `automation_script` set to the text of `automation.js` and `done_url_prefix` set to `<https_localhost>/protected`. The script fills and submits the form on `/login` and does nothing on other pages. The session must end with `closed_by` = DONE. The test then checks every reported cookie's flags against the table above, and checks `/state` for one login.

`selftest.sh` (curl) and `selftest.py` (urllib, for Windows) check the server itself.
