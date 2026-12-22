#!/usr/bin/env python3
"""Trailing-slash redirects for 2786_local-clean-urls-redirect (#2784).

Each /cN/ folder is one case. /c15/ links an endless chain
/jN/ -> /jN/index.php -> /j(N+1)/, which the index does not link.
/c17/ links a 404 with an HTML body, and a redirect loop.
Prints "PORT <n>" once listening, then "REQ <method> <path>" per
request on stderr. Once the file named by the
optional argument exists, /c13/r turns into a loop. --tls PEM serves HTTPS.
"""

import argparse
import os
import re
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PDF = b"%PDF-1.4\n%probe\n1 0 obj<<>>endobj\ntrailer<<>>\n%%EOF\n"


def page(title, links=()):
    body = "".join('<a href="%s">%s</a>\n' % (u, u) for u in links)
    return (
        "<html><head><title>%s</title></head><body><h1>%s</h1>\n%s"
        "</body></html>\n" % (title, title, body)
    ).encode()


INDEX_LINKS = [
    "/c1/a",  # /a -> 301 /a/ (delayed path)
    "/c2/a/",  # /a/ -> 301 /a (named folder URL: check_moved path)
    "/c2b/a",  # c2 through the delayed path
    "/c3/a",
    "/c3/a/",  # both 200, different content
    "/c4/a",
    "/c4/a/",  # PDF at /a, HTML at /a/
    "/c5/a",  # bounce, delayed path
    "/c5b/a/",  # bounce, check_moved path
    "/c6/a",  # -> /c6/a/ refused by -*/c6/a/*
    "/c7/a/",  # -> /c7/a refused by -*/c7/a (check_moved path)
    "/c8/a",  # chain /a -> /a/ -> /b
    "/c9/A",  # case replay /A -> /a -> /a/, delayed path
    "/c9b/A/",  # case replay /A/ -> /a/ -> /a, check_moved path
    "/c10/a/",  # -> /c10/a, a PDF (check_moved path)
    "/c11/r",  # chain /r -> /r/ -> /r/index.php, delayed path
    "/c11b/r/",  # chain /r/ -> /r -> /r/index.php, check_moved path
    "/c12/r",  # loop /r -> /r/ -> /r/index.php -> /r
    "/c13/r",  # a page, then a loop /r <-> /r/ once the switch exists
    "/c16/a?k=1&amp;m=2",  # loop /a?q <-> /a/?q, with & in the query
]

ROUTES = {
    "/": (200, "text/html", page("index", INDEX_LINKS)),
    "/c1/a": (301, "/c1/a/", None),
    "/c1/a/": (200, "text/html", page("c1 folder")),
    "/c2/a/": (301, "/c2/a", None),
    "/c2/a": (200, "text/html", page("c2 page")),
    "/c2b/a/": (301, "/c2b/a", None),
    "/c2b/a": (200, "text/html", page("c2b page", ["/c2b/a/"])),
    "/c3/a": (200, "text/html", page("c3 noslash")),
    "/c3/a/": (200, "text/html", page("c3 slash")),
    "/c4/a": (200, "application/pdf", PDF),
    "/c4/a/": (200, "text/html", page("c4 slash", ["/c4/a"])),
    "/c5/a": (301, "/c5/a/", None),
    "/c5/a/": (301, "/c5/a", None),
    "/c5b/a": (301, "/c5b/a/", None),
    "/c5b/a/": (301, "/c5b/a", None),
    "/c6/a": (301, "/c6/a/", None),
    "/c7/a/": (301, "/c7/a", None),
    "/c8/a": (301, "/c8/a/", None),
    "/c8/a/": (301, "/c8/b", None),
    "/c8/b": (200, "text/html", page("c8 b")),
    "/c9/A": (301, "/c9/a", None),
    "/c9/a": (301, "/c9/a/", None),
    "/c9/a/": (200, "text/html", page("c9 folder")),
    "/c9b/A/": (301, "/c9b/a/", None),
    "/c9b/a/": (301, "/c9b/a", None),
    "/c9b/a": (200, "text/html", page("c9b page")),
    "/c10/a/": (301, "/c10/a", None),
    "/c10/a": (200, "application/pdf", PDF),
    "/c11/r": (301, "/c11/r/", None),
    "/c11/r/": (301, "/c11/r/index.php", None),
    "/c11/r/index.php": (200, "text/html", page("c11 page")),
    "/c11b/r/": (301, "/c11b/r", None),
    "/c11b/r": (301, "/c11b/r/index.php", None),
    "/c11b/r/index.php": (200, "text/html", page("c11b page")),
    "/c12/r": (301, "/c12/r/", None),
    "/c12/r/": (301, "/c12/r/index.php", None),
    "/c12/r/index.php": (301, "/c12/r", None),
    "/c13/r": (200, "text/html", page("c13 page")),
    "/c15/": (200, "text/html", page("c15 start", ["j0/"])),
    "/c17/": (200, "text/html", page("c17 start", ["gone", "/c5/a"])),
    "/c17/gone": (404, "text/html", page("c17 gone")),
    "/c16/a": (301, "/c16/a/?k=1&m=2", None),
    "/c16/a/": (301, "/c16/a?k=1&m=2", None),
}

SWITCHED = {
    "/c13/r": (301, "/c13/r/", None),
    "/c13/r/": (301, "/c13/r", None),
}

ARGS = argparse.ArgumentParser()
ARGS.add_argument("switch", nargs="?")
ARGS.add_argument("--tls", metavar="PEM", help="serve HTTPS with this key+cert")
ARGS = ARGS.parse_args()
SWITCH = ARGS.switch


def chain(path):
    """Route a hop of the endless /c15/ chain, or None."""
    m = re.match(r"^/c15/j([0-9]+)/(index\.php)?$", path)
    if m is None:
        return None
    n = int(m.group(1))
    if m.group(2) is None:
        return (301, "/c15/j%d/index.php" % n, None)
    return (301, "/c15/j%d/" % (n + 1), None)


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, fmt, *args):
        sys.stderr.write("REQ %s %s\n" % (self.command, self.path))
        sys.stderr.flush()

    def do_HEAD(self):
        self.do_GET(head=True)

    def do_GET(self, head=False):
        path = self.path.split("?")[0]
        routes = ROUTES
        if SWITCH is not None and os.path.exists(SWITCH):
            routes = dict(ROUTES, **SWITCHED)
        route = routes.get(path) or chain(path)
        if route is None:
            self.send_response(404)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", "9")
            self.end_headers()
            if not head:
                self.wfile.write(b"not found")
            return
        code, a, b = route
        self.send_response(code)
        if code in (301, 302):
            self.send_header("Location", a)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        self.send_header("Content-Type", a)
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        if not head:
            self.wfile.write(b)


class Server(ThreadingHTTPServer):
    request_queue_size = 32  # BSD/macOS drop connections at Python's default 5


# The shell greps these lines anchored, and a native python writes CRLF.
sys.stdout.reconfigure(newline="\n")
sys.stderr.reconfigure(newline="\n")

srv = Server(("127.0.0.1", 0), H)
if ARGS.tls:
    import ssl

    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(certfile=ARGS.tls)
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
print("PORT %d" % srv.server_address[1], flush=True)
srv.serve_forever()
