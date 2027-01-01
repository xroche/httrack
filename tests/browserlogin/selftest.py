#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check blserver.py with urllib, for runners without bash or curl."""

import json
import os
import re
import socket
import ssl
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True
sys.path.insert(0, HERE)
import blserver  # noqa: E402


ALL = ["sid", "persist", "domcookie", "strict", "jsvisible", "nonesecure", "secureonly"]
V = "[0-9a-f]{16}"
EXPECTED = {
    "sid": r"sid=[0-9a-f]{32}; Path=/; HttpOnly; SameSite=Lax",
    "persist": f"persist={V}; Path=/; Max-Age=3600",
    "domcookie": f"domcookie={V}; Path=/; Domain=localhost",
    "strict": f"strict={V}; Path=/; SameSite=Strict",
    "jsvisible": f"jsvisible={V}; Path=/",
    "nonesecure": f"nonesecure={V}; Path=/; SameSite=None; Secure",
    "secureonly": f"secureonly={V}; Path=/; Secure",
}
# The deletion of each cookie: same Path and Domain, so the browser drops it.
DELETED = {
    "sid": "sid=; Path=/; Max-Age=0; HttpOnly; SameSite=Lax",
    "persist": "persist=; Path=/; Max-Age=0",
    "domcookie": "domcookie=; Path=/; Max-Age=0; Domain=localhost",
    "strict": "strict=; Path=/; Max-Age=0; SameSite=Strict",
    "jsvisible": "jsvisible=; Path=/; Max-Age=0",
    "nonesecure": "nonesecure=; Path=/; Max-Age=0; SameSite=None; Secure",
    "secureonly": "secureonly=; Path=/; Max-Age=0; Secure",
}
failures = []


def check(desc, cond):
    print(("ok   " if cond else "FAIL ") + desc)
    if not cond:
        failures.append(desc)


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args):
        return None


class Client:
    """Requests with no redirect following and a hand-kept cookie jar."""

    def __init__(self, ctx):
        self.jar = {}
        self.opener = urllib.request.build_opener(
            NoRedirect, urllib.request.HTTPSHandler(context=ctx)
        )

    def get(self, url, data=None, cookies=True, host=None):
        body = urllib.parse.urlencode(data).encode() if data else None
        req = urllib.request.Request(url, data=body)
        if host:
            req.add_header("Host", host)
        if cookies and self.jar:
            req.add_header("Cookie", "; ".join(f"{k}={v}" for k, v in self.jar.items()))
        try:
            resp = self.opener.open(req, timeout=10)
        except urllib.error.HTTPError as err:
            resp = err
        with resp:
            text = resp.read().decode("utf-8")
        set_cookies = resp.headers.get_all("Set-Cookie") or []
        for line in set_cookies:
            name, _, value = line.split(";")[0].partition("=")
            self.jar[name] = value
            if "Max-Age=0" in line:
                del self.jar[name]
        return resp.status, resp.headers, set_cookies, text


def check_login_cookies(label, set_cookies, names):
    by_name = {c.split("=")[0]: c for c in set_cookies}
    check(f"{label}: cookie names {sorted(by_name)}", sorted(by_name) == sorted(names))
    for name in names:
        value = by_name.get(name, "")
        check(f"{label}: {name} attributes", re.fullmatch(EXPECTED[name], value))


def values_of(set_cookies):
    return dict(c.split(";")[0].split("=", 1) for c in set_cookies)


def main():
    tmp = tempfile.mkdtemp()
    ready_file = os.path.join(tmp, "ready.json")
    server = subprocess.Popen(
        [sys.executable, os.path.join(HERE, "blserver.py"), "--ready-file", ready_file],
        stdout=subprocess.PIPE,
        text=True,
    )
    try:
        run(server, ready_file)
    finally:
        if server.poll() is None:
            server.kill()
        server.wait()
    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


def run(server, ready_file):
    line = server.stdout.readline()
    for _ in range(300):  # 30s, as wait_until in testlib.sh
        if os.path.exists(ready_file):
            break
        time.sleep(0.1)
    with open(ready_file, encoding="utf-8") as f:
        ready = json.load(f)
    check("ready line on stdout", json.loads(line) == ready)
    http, https = ready["http_localhost"], ready["https_localhost"]
    ctx = ssl.create_default_context(cafile=ready["cert"])

    bad = Client(ctx)
    status, _, set_cookies, text = bad.get(
        http + "/login", {"user": "alice", "pass": "nope"}
    )
    check("wrong password: form again", status == 200 and "LOGIN-FAILED" in text)
    for id_ in ("login", "user", "pass", "go"):
        check(f"form has id {id_}", f'id="{id_}"' in text)
    check("wrong password: no cookie", not set_cookies)

    plain = Client(ctx)
    status, headers, set_cookies, _ = plain.get(
        http + "/login", {"user": "alice", "pass": "secret"}
    )
    check(
        "http login: 302 to /protected",
        (status, headers["Location"]) == (302, "/protected"),
    )
    check_login_cookies("http", set_cookies, ALL[:5])
    logins = [values_of(set_cookies)]

    tls = Client(ctx)
    status, _, set_cookies, _ = tls.get(
        https + "/login", {"user": "alice", "pass": "secret"}
    )
    check("https login: 302", status == 302)
    check_login_cookies("https", set_cookies, ALL)
    logins.append(values_of(set_cookies))

    # Pinning: trust nothing, then compare the peer certificate's SHA-256.
    pin_ctx = ssl.create_default_context()
    pin_ctx.check_hostname = False
    pin_ctx.verify_mode = ssl.CERT_NONE
    with pin_ctx.wrap_socket(
        socket.create_connection(("127.0.0.1", ready["https_port"]))
    ) as sock:
        pins = blserver.der_pins(sock.getpeercert(binary_form=True))
    check("certificate pins", pins == (ready["cert_sha256"], ready["spki_sha256"]))

    status, headers, _, _ = Client(ctx).get(https + "/protected")
    check(
        "no session: wall",
        (status, headers["Location"]) == (302, "/login?next=/protected"),
    )
    check("http session on https", "PROTECTED-OK" in plain.get(https + "/protected")[3])
    check("https session on http", "PROTECTED-OK" in tls.get(http + "/protected")[3])
    text = tls.get(https + "/wall/3")[3]
    check("wall page with session", "WALL-OK-3" in text and 'href="/wall/4"' in text)

    sent = json.loads(tls.get(https + "/cookies")[3])["cookies"]
    check("/cookies echoes all", sorted(sent) == sorted(ALL))

    Client(ctx).get(http + "/expire")
    status, headers, _, _ = tls.get(https + "/wall/4")
    check(
        "after /expire: wall",
        (status, headers["Location"]) == (302, "/login?next=/wall/4"),
    )

    state = json.loads(Client(ctx).get(http + "/state")[3])
    check("/state login hits", state["hits"]["/login"] == 3)
    check("/state protected hits", state["hits"]["/protected"] == 3)
    check(
        "/state counters",
        (state["logins"], state["failed_logins"], state["sessions"]) == (2, 1, 0),
    )

    check(
        "/state issued values match each login",
        [i["cookies"] for i in state["issued"]] == logins,
    )
    check(
        "values differ between logins",
        not set(logins[0].values()) & set(logins[1].values()),
    )
    check(
        "/state persist expiry",
        all(
            abs(i["persist_expires"] - (time.time() + 3600)) < 30
            for i in state["issued"]
        ),
    )
    extended(ready, ctx, tls, logins[1]["sid"])

    set_cookies = tls.get(https + "/logout")[2]
    for name in ALL:
        check(f"/logout deletes {name}", DELETED[name] in set_cookies)
    check("jar empty after /logout", not tls.jar)

    Client(ctx).get(http + "/quit")
    check("server exits on /quit", server.wait(timeout=10) == 0)


def extended(ready, ctx, tls, sid):
    """Check /state headers, /storage, redirects, bl.localhost, scenarios, /log."""
    http, https, iphttp = (
        ready["http_localhost"],
        ready["https_localhost"],
        ready["http"],
    )
    hport, sport = ready["http_port"], ready["https_port"]
    anon = Client(ctx)

    def state(suffix=""):
        return json.loads(anon.get(http + "/state" + suffix)[3])

    tls.get(https + "/cookies")
    st = state()
    raw = st["cookie_header"]["/cookies"]
    check("/state raw Cookie per path", f"sid={sid}" in raw.split("; "))
    check("/state last Cookie", st["last_cookie_header"] == raw)
    anon.get(http + "/login")
    check("/state last Cookie: none", state()["last_cookie_header"] is None)

    page = anon.get(https + "/storage")[3]
    check("/storage reads only", "var marker = null;" in page)
    for word in (
        "STORAGE-PENDING",
        '"PRESENT"',
        '"EMPTY"',
        "indexedDB",
        "/storage/report",
    ):
        check(f"/storage page has {word}", word in page)
    page = anon.get(https + "/storage?set=1")[3]
    marker = re.search(r'var marker = "([0-9a-f]{16})";', page)
    anon.get(https + "/storage/report?status=EMPTY&local=&idb=cc")
    st = state()
    check("/storage marker in /state", marker and st["storage_marker"] == marker[1])
    seen = {"status": "EMPTY", "local": "", "idb": "cc"}
    check("/storage report in /state", st["storage_seen"] == seen)

    xo = Client(ctx)
    loc = xo.get(iphttp + "/xorigin")[1]["Location"]
    check("xorigin without session: wall", loc == "/login?next=/xorigin")
    xo.get(iphttp + "/login", {"user": "alice", "pass": "secret"})
    away = xo.get(iphttp + "/xorigin")[1]["Location"]
    want = f"http://localhost:{hport}/xorigin/away?back=127.0.0.1"
    check("xorigin to localhost", away == want)
    home = Client(ctx).get(away)[1]["Location"]
    check("xorigin back", home == f"http://127.0.0.1:{hport}/xorigin/home")
    check("xorigin ends signed in", "XORIGIN-OK" in xo.get(home)[3])
    loc = anon.get(iphttp + "/to-https?next=/wall/2")[1]["Location"]
    check("to-https from http", loc == f"https://127.0.0.1:{sport}/wall/2")
    loc = anon.get(https + "/to-https?next=/wall/2")[1]["Location"]
    check("to-https on https", loc == "/wall/2")

    check("ready https_bl", ready["https_bl"] == f"https://app.bl.localhost:{sport}")
    bl = Client(ctx)
    bl_host = f"app.bl.localhost:{hport}"
    login = {"user": "alice", "pass": "secret"}
    set_cookies = bl.get(iphttp + "/login", login, host=bl_host)[2]
    dom = [c for c in set_cookies if c.startswith("domcookie=")]
    check(
        "bl domcookie Domain",
        re.fullmatch(f"domcookie={V}; Path=/; Domain=bl.localhost", dom[0]),
    )
    set_cookies = bl.get(iphttp + "/logout", host=bl_host)[2]
    gone = "domcookie=; Path=/; Max-Age=0; Domain=bl.localhost"
    check("bl /logout deletes domcookie with Domain", gone in set_cookies)

    status = anon.get(http + "/login?scenario=bogus")[0]
    check("unknown scenario: 400", status == 400)
    page = anon.get(http + "/login?scenario=fail")[3]
    check("form carries the scenario", 'name="scenario" value="fail"' in page)
    _, _, set_cookies, page = anon.get(http + "/login", {**login, "scenario": "fail"})
    check("fail: LOGIN-FAILED", "LOGIN-FAILED" in page and not set_cookies)
    set_cookies = anon.get(http + "/login", {**login, "scenario": "shortlived"})[2]
    short = [c for c in set_cookies if c.startswith("shortlived=")]
    check(
        "shortlived: one-second cookie",
        len(short) == 1 and short[0].endswith("; Path=/; Max-Age=1"),
    )
    status, _, set_cookies, _ = anon.get(http + "/login?scenario=nocookie", login)
    check("nocookie: 302, no cookie", status == 302 and not set_cookies)
    start = time.monotonic()
    anon.get(http + "/login", {**login, "scenario": "slow"})
    check("slow", time.monotonic() - start >= 1.8)
    start = time.monotonic()
    anon.get(http + "/login", login)
    check("not slow", time.monotonic() - start < 1)
    wa = Client(ctx)
    wa.get(http + "/login", {**login, "scenario": "wall-after=2"})
    codes = [wa.get(f"{http}/wall/{n}")[0] for n in (1, 2, 3)]
    check("wall-after=2", codes == [200, 200, 302])
    st = state("?reset=1")
    last = st["issued"][-4:]
    names = [i["scenario"] for i in last]
    check("scenarios in /state", names == ["nocookie", "slow", "", "wall-after=2"])
    check("nocookie in /state", last[0]["cookies"] == {})

    tls.get(https + "/cookies")
    Client(ctx).get(iphttp + "/login", {"user": "alice", "pass": "nope"})
    log = json.loads(anon.get(http + "/log")[3])
    want = [
        {
            "method": "GET",
            "path": "/cookies",
            "scheme": "https",
            "host": f"localhost:{sport}",
            "cookies": sorted(ALL),
        },
        {
            "method": "POST",
            "path": "/login",
            "scheme": "http",
            "host": f"127.0.0.1:{hport}",
            "cookies": [],
        },
    ]
    headers = [(e.pop("user_agent", 0), e.pop("accept_language", 0)) for e in log]
    check("/log headers", all(lang is None and ua != 0 for ua, lang in headers))
    check("/log entries", log[:2] == want and [e["path"] for e in log[2:]] == ["/log"])
    st = state()
    counts = (st["logins"], st["failed_logins"], st["sessions"], len(st["issued"]))
    check("/state?reset=1 cleared", counts == (0, 1, 0, 0) and not st["storage_marker"])
    anon.get(http + "/reset")
    st = state()
    check("/reset", st["hits"] == {"/state": 1} and st["failed_logins"] == 0)


if __name__ == "__main__":
    sys.exit(main())
