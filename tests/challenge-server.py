#!/usr/bin/env python3
"""A bot challenge and a login redirect, for 2801_local-challenge-hook.

/page.html answers a cf-mitigated 403 that sets the clearance cookie, and 200
once the request carries it. /members.html redirects to a login page. Each
request prints "HIT <path> <cookie>". Prints "PORT <n>" once listening.
"""

import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

INDEX = b'<html><body><a href="page.html">p</a> <a href="members.html">m</a>'
INDEX += b"</body></html>"
CLEARANCE = "cf_clearance=solved"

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
            return self.reply(200, INDEX)
        if path == "/page.html":
            if CLEARANCE in cookie:
                return self.reply(200, b"<html><body>REAL CONTENT</body></html>")
            return self.reply(
                403,
                b"<html><body>CHALLENGE BODY</body></html>",
                [("cf-mitigated", "challenge"), ("Set-Cookie", CLEARANCE + "; Path=/")],
            )
        if path == "/members.html":
            return self.reply(
                302, b"moved", [("Location", "/account/login.php?next=/members.html")]
            )
        if path == "/account/login.php":
            return self.reply(200, b"<html><body>LOGIN FORM</body></html>")
        return self.reply(404, b"no")

    do_HEAD = do_GET

    def reply(self, code, body, headers=()):
        self.send_response(code)
        for name, value in headers:
            self.send_header(name, value)
        self.send_header("Content-Type", "text/html")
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
