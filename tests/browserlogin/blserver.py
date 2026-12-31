#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Local login site for the browser-login conformance tests (stdlib only)."""

import argparse
import base64
import hashlib
import html
import json
import os
import secrets
import ssl
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
CERT = os.path.join(HERE, "testcert.pem")
KEY = os.path.join(HERE, "testkey.pem")
AUTOMATION = os.path.join(HERE, "automation.js")
USER, PASSWORD = "alice", "secret"
WALL_PAGES = 20
SLOW_SECONDS = 2
PERSIST_AGE = 3600
# Requests that drive the tests: not counted as the last request a browser made.
CONTROL = {"/state", "/log", "/reset", "/quit"}

LOGIN_FORM = """<!DOCTYPE html>
<html><head><title>Login</title></head><body>
<h1>Login</h1>{error}
<form id="login" method="post" action="/login">
<input type="hidden" name="next" value="{next}">
<input type="hidden" name="scenario" value="{scenario}">
<label>User <input id="user" name="user" type="text"></label>
<label>Password <input id="pass" name="pass" type="password"></label>
<button id="go" type="submit">Log in</button>
</form>{heartbeat}</body></html>
"""

# A popup's login page polls this while its window lives.
HEARTBEAT = '<script>setInterval(function () { fetch("/popup/alive"); }, 200);</script>'

STORAGE_PAGE = """<!DOCTYPE html>
<html><head><title>Storage</title></head><body>
<p id="storage">STORAGE-PENDING</p>
<script>
(function () {
    var marker = %s;
    var out = document.getElementById("storage");
    var local = null;
    function done(idb) {
        var status = local && idb ? "PRESENT" : local || idb ? "PARTIAL" : "EMPTY";
        out.textContent = "STORAGE-" + status + " local=" + (local || "") +
            " idb=" + (idb || "");
        document.title = out.textContent;
        var q = new URLSearchParams({status: status, local: local || "",
            idb: idb || ""});
        var sent = fetch("/storage/report?" + q.toString());
        // leave once the report is in, so a close on load cannot cut the writes
        if (marker) {
            sent.then(function () {
                location.href = "/storage/saved";
            });
        }
    }
    try {
        if (marker) {
            localStorage.setItem("blmarker", marker);
        }
        local = localStorage.getItem("blmarker");
    } catch (e) {
        local = null;
    }
    var req;
    try {
        req = indexedDB.open("blserver", 1);
    } catch (e) {
        done(null);
        return;
    }
    req.onupgradeneeded = function () {
        req.result.createObjectStore("kv");
    };
    req.onerror = function () {
        done(null);
    };
    req.onsuccess = function () {
        var tx = req.result.transaction("kv", "readwrite");
        var store = tx.objectStore("kv");
        if (marker) {
            store.put(marker, "marker");
        }
        var get = store.get("marker");
        tx.oncomplete = function () {
            done(get.result);
        };
        tx.onabort = function () {
            done(null);
        };
    };
})();
</script></body></html>
"""


def der_item(data, pos):
    """Return (tag, content start, content end) of the DER item at pos."""
    tag, length = data[pos], data[pos + 1]
    pos += 2
    if length & 0x80:
        count = length & 0x7F
        length = int.from_bytes(data[pos : pos + count], "big")
        pos += count
    return tag, pos, pos + length


def cert_pins(path):
    """Return the SHA-256 of the certificate and of its public key (SPKI)."""
    with open(path, encoding="ascii") as f:
        return der_pins(ssl.PEM_cert_to_DER_cert(f.read()))


def der_pins(der):
    """Return the SHA-256 of a DER certificate and of its public key (SPKI)."""
    _, cert_start, _ = der_item(der, 0)
    _, pos, _ = der_item(der, cert_start)
    # tbsCertificate: [0] version, serial, signature, issuer, validity, subject, SPKI
    if der[pos] == 0xA0:
        pos = der_item(der, pos)[2]
    for _ in range(5):
        pos = der_item(der, pos)[2]
    spki_end = der_item(der, pos)[2]
    cert_hex = hashlib.sha256(der).hexdigest().upper()
    spki = base64.b64encode(hashlib.sha256(der[pos:spki_end]).digest())
    return ":".join(cert_hex[i : i + 2] for i in range(0, 64, 2)), spki.decode()


POPUP_PAGE = """<!DOCTYPE html>
<html><head><title>Popup login</title></head><body>
<p id="popup">POPUP-WAITING</p>
<script>
(function () {
    var kind = %(kind)s;
    var then = %(then)s;
    var leak = %(leak)s;
    var token = %(token)s;
    var stay = %(stay)s;
    var watch = %(watch)s;
    var fallback = "/popup/done?via=timeout";
    var wait = %(wait)d;
    var gone = false;
    function go(url) {
        if (!gone) {
            gone = true;
            location.href = url;
        }
    }
    var load = "location.href = " + JSON.stringify(leak) + ";";
    var script = "opener.postMessage({blToken: " + JSON.stringify(token) +
        "}, '*'); " + load;
    var html = "<script>" + script + "<\\/script>";
    var first = "about:blank";
    if (kind === "https") {
        first = then;
    } else if (kind === "data") {
        first = "data:text/html," + encodeURIComponent(html);
    } else if (kind === "blob") {
        first = URL.createObjectURL(new Blob([html], {type: "text/html"}));
    } else if (kind === "javascript") {
        // the leak page posts the token once it loads, so the session waits for it
        first = "javascript:" + load + "void 0";
    }
    var w = window.open(first, "blpopup", "width=480,height=360");
    if (w && kind === "blank") {
        w.location.href = then;
    }
    if (stay === "1") {
        if (watch === "1" && w) {
            var poll = setInterval(function () {
                if (w.closed) {
                    clearInterval(poll);
                    fetch("/popup/closed");
                }
            }, 100);
        }
        return;
    }
    window.addEventListener("message", function (e) {
        if (e.data && typeof e.data.blToken === "string") {
            go("/popup/redeem?token=" + encodeURIComponent(e.data.blToken));
        }
    });
    setTimeout(function () {
        go(fallback);
    }, wait);
})();
</script></body></html>
"""

# The popup's page: with the seed cookie, it hands a token to its opener, then
# closes itself.
POPUP_AUTH_PAGE = """<!DOCTYPE html>
<html><head><title>Popup sign-in</title></head><body>
<p id="ok">POPUP-AUTH</p>
<script>
var token = %s;
if (window.opener) {
    window.opener.postMessage({blToken: token}, "*");
}
window.close();
</script></body></html>
"""


# Where a popup lands on its opener's host: the login form automation.js fills.
LANDING = "/login?next=/popup/landed&popup="


class State:
    """Sessions and hit counts, shared by the HTTP and HTTPS servers."""

    def __init__(self):
        self.lock = threading.Lock()
        self.quit = threading.Event()
        self.ports = {}
        self.reset()

    def reset(self):
        """Forget every session, counter, log entry and marker. Hold the lock."""
        self.sessions = {}  # sid -> protected hits left, or None for no limit
        self.hits = {}
        self.logins = 0
        self.failed_logins = 0
        self.issued = []
        self.log = []
        self.cookie_header = {}
        self.last_cookie_header = None
        self.storage_marker = None
        self.storage_seen = None
        self.popup_tokens = set()
        self.popup_seeds = set()
        self.popupck = None  # the last popupck value set

    def snapshot(self):
        """Return /state's JSON object. Hold the lock."""
        return {
            "hits": self.hits,
            "sessions": len(self.sessions),
            "logins": self.logins,
            "failed_logins": self.failed_logins,
            "issued": self.issued,
            "cookie_header": self.cookie_header,
            "last_cookie_header": self.last_cookie_header,
            "storage_marker": self.storage_marker,
            "storage_seen": self.storage_seen,
            "popupck": self.popupck,
        }


def cookie_specs(https, domain):
    """Return (name, attributes) of the login cookies, named by kind."""
    specs = [
        ("sid", "HttpOnly; SameSite=Lax"),
        ("persist", f"Max-Age={PERSIST_AGE}"),
        ("domcookie", f"Domain={domain}"),
        ("strict", "SameSite=Strict"),
        ("jsvisible", ""),
    ]
    if https:
        specs += [("nonesecure", "SameSite=None; Secure"), ("secureonly", "Secure")]
    return specs


def login_cookies(values, https, domain):
    """Return the Set-Cookie values that a login sends, with values[name]."""
    return [
        f"{name}={values[name]}; Path=/" + (f"; {attrs}" if attrs else "")
        for name, attrs in cookie_specs(https, domain)
    ]


def logout_cookies(https, domain):
    """Return the Set-Cookie values that delete every login cookie.

    Each deletion keeps the Domain and Path of the cookie it deletes, or the
    browser keeps the original."""
    out = []
    for name, attrs in cookie_specs(https, domain):
        attrs = attrs.replace(f"Max-Age={PERSIST_AGE}", "")
        out.append(f"{name}=; Path=/; Max-Age=0" + (f"; {attrs}" if attrs else ""))
    return out


def parse_scenario(text):
    """Return the scenario dict of a comma-separated list, or None if unknown."""
    out = {
        "slow": False,
        "fail": False,
        "nocookie": False,
        "shortlived": None,
        "wall_after": None,
    }
    for word in filter(None, text.split(",")):
        name, sep, arg = word.partition("=")
        if name in ("slow", "fail", "nocookie") and not sep:
            out[name] = True
        elif name == "shortlived" and not sep:
            out["shortlived"] = 1
        elif name == "shortlived" and arg.isdigit() and 0 < int(arg) <= 60:
            out["shortlived"] = int(arg)
        elif name == "wall-after" and arg.isdigit():
            out["wall_after"] = int(arg)
        else:
            return None
    return out


class Handler(BaseHTTPRequestHandler):
    server_version = "blserver/1"
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        if self.server.verbose:
            sys.stderr.write("%s %s\n" % (self.server.scheme, fmt % args))

    @property
    def state(self):
        return self.server.state

    def host_name(self):
        """Return the request's host name, without port or IPv6 brackets."""
        host = self.headers.get("Host", "127.0.0.1")
        if host.startswith("["):
            return host[1 : host.find("]")]
        return host.rsplit(":", 1)[0]

    def cookie_domain(self):
        """Return domcookie's Domain: bl.localhost for a *.bl.localhost host."""
        host = self.host_name()
        if self.server.cookie_domain:
            return self.server.cookie_domain
        return "bl.localhost" if host.endswith(".bl.localhost") else host

    def raw_cookie(self):
        """Return the Cookie header as sent, or None."""
        headers = self.headers.get_all("Cookie")
        return "; ".join(headers) if headers else None

    def request_cookies(self):
        jar = {}
        for header in self.headers.get_all("Cookie") or []:
            for part in header.split(";"):
                name, sep, value = part.strip().partition("=")
                if sep:
                    jar[name] = value
        return jar

    def has_session(self):
        """Is the sid valid? Each call spends one hit of a wall-after budget."""
        sid = self.request_cookies().get("sid")
        with self.state.lock:
            if sid not in self.state.sessions:
                return False
            left = self.state.sessions[sid]
            if left is None:
                return True
            if left <= 0:
                del self.state.sessions[sid]
                return False
            self.state.sessions[sid] = left - 1
            return True

    def send(self, code, body, ctype="text/html; charset=utf-8", headers=()):
        data = body.encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        for name, value in headers:
            self.send_header(name, value)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(data)

    def send_json(self, obj, headers=()):
        self.send(200, json.dumps(obj, sort_keys=True), "application/json", headers)

    def redirect(self, location, headers=()):
        self.send(302, "", headers=[("Location", location), *headers])

    def to_login(self, path):
        self.redirect("/login?next=" + urllib.parse.quote(path, safe="/"))

    def form(self, next_path, scenario="", error="", heartbeat=False):
        if error:
            error = f'<p id="error">LOGIN-FAILED: {html.escape(error)}</p>'
        page = LOGIN_FORM.format(
            error=error,
            next=html.escape(next_path),
            scenario=html.escape(scenario),
            heartbeat=HEARTBEAT if heartbeat else "",
        )
        self.send(200, page)

    def record(self, url):
        """Count the request, log it, and keep its Cookie header."""
        raw = self.raw_cookie()
        entry = {
            "method": self.command,
            "path": self.path,
            "host": self.headers.get("Host"),
            "scheme": self.server.scheme,
            "cookies": sorted(self.request_cookies()),
            "user_agent": self.headers.get("User-Agent"),
            "accept_language": self.headers.get("Accept-Language"),
        }
        with self.state.lock:
            self.state.hits[url.path] = self.state.hits.get(url.path, 0) + 1
            self.state.log.append(entry)
            if url.path not in CONTROL:
                self.state.cookie_header[url.path] = raw
                self.state.last_cookie_header = raw

    def host_url(self, scheme, host, path):
        """Return an absolute URL on this server's port for scheme."""
        return base_url(scheme, host, self.state.ports[scheme]) + path

    def other_host(self):
        """Return the loopback name that is not this request's host."""
        host = self.host_name()
        return self.server.bind_host if host == "localhost" else "localhost"

    def known_host(self, host):
        """Is host one of the names this server answers on?"""
        return host in ("localhost", self.server.bind_host) or (host + ".").endswith(
            ".bl.localhost."
        )

    def do_HEAD(self):
        self.do_GET()

    def do_GET(self):
        url = urllib.parse.urlsplit(self.path)
        path = url.path
        query = urllib.parse.parse_qs(url.query)
        self.record(url)
        https = self.server.scheme == "https"
        if path == "/":
            self.send(200, '<a href="/login">login</a> <a href="/protected">p</a>')
        elif path == "/login":
            scenario = query.get("scenario", [""])[0]
            parsed = parse_scenario(scenario)
            if parsed is None:
                self.send(400, "unknown scenario", "text/plain; charset=utf-8")
                return
            if parsed["slow"]:
                time.sleep(SLOW_SECONDS)
            self.form(
                safe_next(query.get("next", ["/protected"])[0]),
                scenario,
                heartbeat="popup" in query,
            )
        elif path == "/protected":
            if not self.has_session():
                self.to_login("/protected")
                return
            body = '<p id="ok">PROTECTED-OK</p><a href="/wall/1">wall</a>'
            self.send(200, body)
        elif path == "/wall" or path.startswith("/wall/"):
            self.wall(path)
        elif path.startswith("/xorigin"):
            self.xorigin(path, query)
        elif path == "/to-https":
            next_path = safe_next(query.get("next", ["/protected"])[0])
            if not https:
                next_path = self.host_url("https", self.host_name(), next_path)
            self.redirect(next_path)
        elif path == "/close-window":
            # A backend ends the session as DONE_WINDOW when the page closes it.
            self.send(200, '<p id="ok">CLOSING</p><script>window.close();</script>')
        elif path == "/storage":
            self.storage(query)
        elif path == "/storage/saved":
            self.send(200, '<p id="ok">STORAGE-SAVED</p>')
        elif path == "/storage/report":
            seen = {k: query.get(k, [""])[0] for k in ("status", "local", "idb")}
            with self.state.lock:
                self.state.storage_seen = seen
            self.send_json({"recorded": True})
        elif path == "/popup" or path.startswith("/popup/"):
            self.popup(path, query)
        elif path == "/cookies":
            raw = self.headers.get_all("Cookie") or []
            self.send_json({"cookies": self.request_cookies(), "raw": raw})
        elif path == "/state":
            with self.state.lock:
                body = json.dumps(self.state.snapshot(), sort_keys=True)
                if query.get("reset"):
                    self.state.reset()
            self.send(200, body, "application/json")
        elif path == "/reset":
            with self.state.lock:
                self.state.reset()
            self.send_json({"reset": True})
        elif path == "/log":
            with self.state.lock:
                body = json.dumps(self.state.log)
            self.send(200, body, "application/json")
        elif path == "/expire":
            with self.state.lock:
                self.state.sessions.clear()
            self.send_json({"expired": True})
        elif path == "/logout":
            with self.state.lock:
                self.state.sessions.clear()
            gone = logout_cookies(https, self.cookie_domain())
            self.send_json({"logged_out": True}, [("Set-Cookie", c) for c in gone])
        elif path == "/quit":
            self.send_json({"quit": True})
            self.state.quit.set()
        else:
            self.send(404, "not found", "text/plain; charset=utf-8")

    def wall(self, path):
        """Serve /wall/1 to /wall/N, each linking to the next, behind the login."""
        if not self.has_session():
            self.to_login(path)
            return
        tail = path[len("/wall/") :]
        page = int(tail) if tail.isdigit() else 0
        link = f'<a href="/wall/{page + 1}">next</a>' if page < WALL_PAGES else ""
        self.send(200, f'<p id="ok">WALL-OK-{page}</p>{link}')

    def xorigin(self, path, query):
        """/xorigin (login wall) -> other host /xorigin/away -> /xorigin/home."""
        if path == "/xorigin/away":
            back = query.get("back", [""])[0]
            if not self.known_host(back):
                self.send(400, "bad back host", "text/plain; charset=utf-8")
                return
            self.redirect(self.host_url(self.server.scheme, back, "/xorigin/home"))
        elif path not in ("/xorigin", "/xorigin/home"):
            self.send(404, "not found", "text/plain; charset=utf-8")
        elif not self.has_session():
            self.to_login(path)
        elif path == "/xorigin":
            away = "/xorigin/away?back=" + urllib.parse.quote(self.host_name())
            self.redirect(self.host_url(self.server.scheme, self.other_host(), away))
        else:
            self.send(200, '<p id="ok">XORIGIN-OK</p>')

    def new_popup_token(self):
        """Return a token that /popup/redeem accepts once."""
        token = secrets.token_hex(8)
        with self.state.lock:
            self.state.popup_tokens.add(token)
        return token

    def popup(self, path, query):
        """Serve the popup sign-in pages, modelled on msal-browser loginPopup."""
        scheme = self.server.scheme
        other = self.other_host()
        if path == "/popup":
            kind = query.get("open", ["blank"])[0]
            stay = query.get("stay", ["0"])[0] == "1"
            closes = query.get("close", ["0"])[0] == "1"
            lands = query.get("land", ["0"])[0]
            if kind not in ("blank", "https", "data", "blob", "javascript"):
                self.send(400, "unknown popup kind", "text/plain; charset=utf-8")
                return
            then = "/login?next=/popup/auth&popup=stay" if stay else "/popup/auth"
            if closes:
                then = "/popup/close"
            elif lands == "1":
                then = "/popup/bounce?host=" + urllib.parse.quote(self.host_name())
            leak = self.host_url(scheme, other, "/popup/leak?kind=" + kind)
            fields = {
                "kind": json.dumps(kind),
                "then": json.dumps(
                    self.host_url(scheme, self.host_name(), LANDING + "direct")
                    if lands == "direct"
                    else self.host_url(scheme, other, then)
                ),
                "leak": json.dumps(leak),
                "token": json.dumps(self.new_popup_token()),
                "stay": json.dumps("1" if stay else "0"),
                "watch": json.dumps("1" if stay else "0"),
                "wait": 10000 if kind in ("blank", "https") else 3000,
            }
            self.send(200, POPUP_PAGE % fields)
        elif path == "/popup/seed":
            seed = secrets.token_hex(8)
            with self.state.lock:
                self.state.popup_seeds.add(seed)
            self.redirect(
                "/popup/seeded", [("Set-Cookie", f"popupseed={seed}; Path=/")]
            )
        elif path == "/popup/seeded":
            self.send(200, '<p id="ok">POPUP-SEEDED</p>')
        elif path == "/popup/bounce":
            # msal's shape: the sign-in host sends the popup to the app's host.
            host = query.get("host", [""])[0]
            if not self.known_host(host):
                self.send(400, "unknown host", "text/plain; charset=utf-8")
                return
            self.redirect(self.host_url(scheme, host, LANDING + "land"))
        elif path in ("/popup/closed", "/popup/alive"):
            self.send(200, path[7:], "text/plain; charset=utf-8")
        elif path == "/popup/close":
            self.send(200, '<p id="ok">POPUP-CLOSE</p><script>window.close();</script>')
        elif path == "/popup/auth" and not self.has_popup_seed():
            self.send(403, '<p id="error">POPUP-NO-SEED</p>')
        elif path in ("/popup/auth", "/popup/leak"):
            value = secrets.token_hex(8)
            with self.state.lock:
                self.state.popupck = value
            cookie = "popupck=" + value + "; Path=/"
            body = POPUP_AUTH_PAGE % json.dumps(self.new_popup_token())
            self.send(200, body, headers=[("Set-Cookie", cookie)])
        elif path == "/popup/redeem":
            token = query.get("token", [""])[0]
            with self.state.lock:
                valid = token in self.state.popup_tokens
                self.state.popup_tokens.discard(token)
            if valid:
                self.login("/popup/done?via=token", "popup", parse_scenario(""))
            else:
                self.send(403, '<p id="error">POPUP-BAD-TOKEN</p>')
        elif path == "/popup/done":
            via = html.escape(query.get("via", [""])[0])
            self.send(200, f'<p id="ok">POPUP-DONE via={via}</p>')
        else:
            self.send(404, "not found", "text/plain; charset=utf-8")

    def has_popup_seed(self):
        """Does the request carry a popupseed cookie that /popup/seed set?"""
        seed = self.request_cookies().get("popupseed")
        with self.state.lock:
            return seed in self.state.popup_seeds

    def storage(self, query):
        """Serve the storage marker page. ?set=1 writes a new random marker."""
        marker = None
        if query.get("set"):
            marker = secrets.token_hex(8)
            with self.state.lock:
                self.state.storage_marker = marker
        self.send(200, STORAGE_PAGE % json.dumps(marker))

    def do_POST(self):
        url = urllib.parse.urlsplit(self.path)
        self.record(url)
        if url.path != "/login":
            self.send(404, "not found", "text/plain; charset=utf-8")
            return
        length = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(min(length, 65536)).decode("utf-8", "replace")
        fields = urllib.parse.parse_qs(body)
        query = urllib.parse.parse_qs(url.query)
        next_path = safe_next(fields.get("next", ["/protected"])[0])
        scenario = fields.get("scenario", query.get("scenario", [""]))[0]
        parsed = parse_scenario(scenario)
        if parsed is None:
            self.send(400, "unknown scenario", "text/plain; charset=utf-8")
            return
        if parsed["slow"]:
            time.sleep(SLOW_SECONDS)
        user = fields.get("user", [""])[0]
        password = fields.get("pass", [""])[0]
        if parsed["fail"] or user != USER or password != PASSWORD:
            with self.state.lock:
                self.state.failed_logins += 1
            self.form(next_path, scenario, "wrong user or password")
            return
        self.login(next_path, scenario, parsed)

    def login(self, next_path, scenario, parsed):
        """Open a session, send its cookies and redirect to next_path."""
        https = self.server.scheme == "https"
        sid = secrets.token_hex(16)
        values = {name: secrets.token_hex(8) for name, _ in cookie_specs(https, "")}
        values["sid"] = sid
        issued = {
            "scheme": self.server.scheme,
            "host": self.host_name(),
            "scenario": scenario,
            "cookies": {} if parsed["nocookie"] else values,
            "persist_expires": None,
        }
        cookies = []
        if not parsed["nocookie"]:
            cookies = login_cookies(values, https, self.cookie_domain())
            issued["persist_expires"] = int(time.time()) + PERSIST_AGE
        if parsed["shortlived"]:
            issued["shortlived"] = secrets.token_hex(8)
            age = parsed["shortlived"]
            cookies.append(f"shortlived={issued['shortlived']}; Path=/; Max-Age={age}")
        with self.state.lock:
            self.state.sessions[sid] = parsed["wall_after"]
            self.state.logins += 1
            self.state.issued.append(issued)
        self.redirect(next_path, [("Set-Cookie", c) for c in cookies])


def safe_next(path):
    """Keep a redirect target on this site."""
    if path.startswith("/") and not path.startswith("//"):
        return path
    return "/protected"


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, request, client_address):
        # A client that refuses the test certificate is expected noise.
        err = sys.exc_info()[1]
        if self.verbose or not isinstance(err, (ssl.SSLError, ConnectionError)):
            super().handle_error(request, client_address)


def make_server(args, port, scheme, state):
    server = Server((args.host, port), Handler)
    server.scheme = scheme
    server.state = state
    server.verbose = args.verbose
    server.cookie_domain = args.cookie_domain
    server.bind_host = args.host
    if scheme == "https":
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(CERT, KEY)
        # The handshake runs in the request thread, so a stuck client blocks nobody.
        server.socket = ctx.wrap_socket(
            server.socket, server_side=True, do_handshake_on_connect=False
        )
    return server


def base_url(scheme, host, port):
    if ":" in host:
        host = f"[{host}]"
    return f"{scheme}://{host}:{port}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=0)
    parser.add_argument("--tls-port", type=int, default=0)
    parser.add_argument("--ready-file")
    parser.add_argument(
        "--cookie-domain", help="Domain= of domcookie (default: the request host)"
    )
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()

    state = State()
    servers = [
        make_server(args, args.port, "http", state),
        make_server(args, args.tls_port, "https", state),
    ]
    for server in servers:
        threading.Thread(target=server.serve_forever, daemon=True).start()

    http_port = servers[0].server_address[1]
    https_port = servers[1].server_address[1]
    state.ports.update(http=http_port, https=https_port)
    sha256, spki = cert_pins(CERT)
    ready = {
        "http": base_url("http", args.host, http_port),
        "https": base_url("https", args.host, https_port),
        "http_localhost": base_url("http", "localhost", http_port),
        "https_localhost": base_url("https", "localhost", https_port),
        "http_bl": base_url("http", "app.bl.localhost", http_port),
        "https_bl": base_url("https", "app.bl.localhost", https_port),
        "http_port": http_port,
        "https_port": https_port,
        "cert": CERT,
        "cert_sha256": sha256,
        "spki_sha256": spki,
        "automation_script": AUTOMATION,
        "user": USER,
        "password": PASSWORD,
        "pid": os.getpid(),
        "number_probe": 1.5,
    }
    line = json.dumps(ready, sort_keys=True)
    if args.ready_file:
        tmp = args.ready_file + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            f.write(line + "\n")
        os.replace(tmp, args.ready_file)
    print(line, flush=True)

    try:
        while not state.quit.wait(0.5):
            pass
    except KeyboardInterrupt:
        pass
    for server in servers:
        server.shutdown()
        server.server_close()


if __name__ == "__main__":
    main()
