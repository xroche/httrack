#!/usr/bin/env python3
"""Bot challenges and redirects, for 2812_local-challenge-hook.

Each path moves through its stages by the clear_<name> cookie it sets, so the
server keeps no state. Each request prints "HIT <cmd> <path> <cookie>". Prints
"PORT <n>" once listening.
"""

import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

INDEX = (
    b"<html><body>"
    + b"".join(
        b'<a href="%s">x</a>' % n
        for n in (
            b"page.html",
            b"busy.html",
            b"flaky.html",
            b"members.html",
            b"signin.html",
            b"old.html",
        )
    )
    + b'<img src="img"></body></html>'
)
PNG = b"\x89PNG\r\n\x1a\n" + b"\0" * 32
HTML = "text/html"
CHALLENGE = b"<html><body>CHALLENGE BODY</body></html>"

# path -> stages: (status, extra headers, content type, body); the stage is the
# value of the clear_<name> cookie, 0 when absent, and each non-final stage sets
# the next one.
CF = [("cf-mitigated", "challenge")]
STAGES = {
    "page.html": [(403, CF, HTML, CHALLENGE), (200, [], HTML, b"PAGE CONTENT")],
    "busy.html": [(503, CF, HTML, CHALLENGE), (200, [], HTML, b"BUSY CONTENT")],
    "flaky.html": [
        (403, CF, HTML, CHALLENGE),
        (500, [], HTML, b"oops"),
        (200, [], HTML, b"FLAKY CONTENT"),
    ],
    # more challenges than the redirect hops a link may take
    "img": [(403, CF, HTML, CHALLENGE)] * 8 + [(200, [], "image/png", PNG)],
    "members.html": [
        (302, [("Location", "/account/login.php")], HTML, b"moved"),
        (200, [], HTML, b"MEMBERS CONTENT"),
    ],
    "signin.html": [(302, [("Location", "/account/login.php")], HTML, b"moved")],
    "old.html": [(302, [("Location", "/new.html")], HTML, b"moved")],
    "account/login.php": [(200, [], HTML, b"LOGIN FORM")],
    "new.html": [(200, [], HTML, b"NEW CONTENT")],
}

lock = threading.Lock()


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, *args):
        pass

    def do_GET(self):
        path = self.path.split("?")[0]
        cookie = self.headers.get("Cookie", "-")
        with lock:
            print("HIT %s %s %s" % (self.command, path, cookie), flush=True)
        if path in ("/", "/index.html"):
            return self.reply(200, [], HTML, INDEX)
        name = path.lstrip("/")
        if name not in STAGES:
            return self.reply(404, [], HTML, b"no")
        key = "clear_" + name.replace("/", "_").replace(".", "_")
        stage = 0
        for part in cookie.split(";"):
            k, _, v = part.strip().partition("=")
            if k == key and v.isdigit():
                stage = int(v)
        stages = STAGES[name]
        code, headers, ctype, body = stages[min(stage, len(stages) - 1)]
        headers = list(headers)
        if stage + 1 < len(stages):
            headers.append(("Set-Cookie", "%s=%d; Path=/" % (key, stage + 1)))
        self.reply(code, headers, ctype, body)

    do_HEAD = do_GET

    def reply(self, code, headers, ctype, body):
        self.send_response(code)
        for name, value in headers:
            self.send_header(name, value)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)


class Server(ThreadingHTTPServer):
    request_queue_size = 32  # BSD/macOS drop connections at Python's default 5


# The shell greps these lines anchored, and a native python writes CRLF.
sys.stdout.reconfigure(newline="\n")

srv = Server(("127.0.0.1", 0), Handler)
print("PORT %d" % srv.server_address[1], flush=True)
srv.serve_forever()
