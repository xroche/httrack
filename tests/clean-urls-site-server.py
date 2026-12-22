#!/usr/bin/env python3
"""A small CMS-like site for the --clean-urls crawl tests (#2784).

Prints "PORT <n>" once listening, then "REQ <method> <path> <status>" per
request on stderr. Every reply carries an ETag and answers a matching
If-None-Match with 304. While the file named by argv[1] exists, /a serves a
PDF rather than its HTML page, /b a page rather than a PDF, and /c redirects.
With a second argument "types", the home page also links /b and /c.
"""

import hashlib
import os
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PDF = b"%PDF-1.4\n%fixture\n1 0 obj<<>>endobj\ntrailer<<>>\n%%EOF\n"
PNG = (
    b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR\x00\x00\x00\x01\x00\x00\x00\x01"
    b"\x08\x06\x00\x00\x00\x1f\x15\xc4\x89\x00\x00\x00\rIDATx\x9cc\xf8\x0f"
    b"\x00\x00\x01\x01\x00\x05\x18\xd8N\x00\x00\x00\x00IEND\xaeB`\x82"
)
RSS = b'<?xml version="1.0"?><rss version="2.0"><channel></channel></rss>\n'
SWITCH = sys.argv[1] if len(sys.argv) > 1 else None


def page(title, links=(), head=""):
    body = "".join('<a href="%s">%s</a>\n' % (u, u) for u in links)
    return (
        "<html><head><title>%s</title>%s</head><body><h1>%s</h1>\n%s"
        "</body></html>\n" % (title, head, title, body)
    ).encode()


HOME_LINKS = [
    "/about",
    "/node/12",
    "/wiki/Main_Page",
    "/blog/",
    "/docs/index.html",
    "/old/page.html",
    "/about.php",
    "/forum?page=2",
    "/feed",
    "/moved",
    "/missing",
    "/a",
    "/a/",
    "/pdf/a",
    "/pdf/a/",
    "/~jdoe/",
    "/~hts-tmp/",
    "/Upper.HTM",
    "/x.shtml",
]
if len(sys.argv) > 2 and sys.argv[2] == "types":
    HOME_LINKS += ["/b", "/c"]

PAGES = {
    "/": ("home", HOME_LINKS, ""),
    # Drupal: an alias, and the node it shortlinks to
    "/about": (
        "about",
        [
            "/",
            "/about",
            "/blog/#top",
            "/docs/index.html#top",
            "/forum?page=2",
            "/logo.png",
        ],
        '<link rel="shortlink" href="/node/12">',
    ),
    "/node/12": ("node 12", ["/about"], ""),
    # MediaWiki
    "/wiki/Main_Page": (
        "main page",
        ["/wiki/Node.js", "/wiki/Talk:Foo", "/wiki/D.C.", "/w/index.php?title=X"],
        "",
    ),
    "/wiki/Node.js": ("node.js", ["/wiki/Main_Page"], ""),
    "/wiki/Talk:Foo": ("talk foo", ["/wiki/Main_Page#top"], ""),
    "/wiki/D.C.": ("d.c.", [], ""),
    "/w/index.php": ("edit x", [], ""),
    # WordPress: folder URLs, and the index linked by name
    "/blog/": ("blog", ["/blog/2024/05/hello/"], ""),
    "/docs/index.html": ("docs", [], ""),
    "/blog/2024/05/hello/": ("hello", ["/blog/", "./"], ""),
    "/old/page.html": ("old page", [], ""),
    "/about.php": ("about php", [], ""),
    "/forum": ("forum page 2", ["/moved2/"], ""),
    "/forum2.php": ("forum2 php", [], ""),
    "/a": ("a noslash", [], ""),
    "/a/": ("a slash", [], ""),
    "/pdf/a/": ("pdf folder", ["/pdf/a"], ""),
    "/~jdoe/": ("jdoe", [], ""),
    "/~hts-tmp/": ("tmp name", [], ""),
    "/Upper.HTM": ("upper htm", [], ""),
    "/x.shtml": ("x shtml", [], ""),
    "/b": ("b page", [], ""),
    "/c": ("c page", [], ""),
    "/c2": ("c2 page", [], ""),
    # -%t: a file at /t, and a page under /t/
    "/clash/": ("clash", ["/t", "/t/page"], ""),
    "/t/page": ("t page", [], ""),
    # two ':' pages, and a page whose name ends like index.html
    "/colon/": ("colon", ["/colon/Help:A", "/colon/Help:B", "/colon/myindex.html"], ""),
    "/colon/Help:A": ("help a", [], ""),
    "/colon/Help:B": ("help b", [], ""),
    "/colon/myindex.html": ("my index", [], ""),
    # -%g page strips the whole first query and part of the second
    "/query/": ("query", ["/query/full?page=2", "/query/part?page=2&sort=x"], ""),
    "/query/full": ("full", [], ""),
    "/query/part": ("part", [], ""),
}

FILES = {
    "/logo.png": ("image/png", PNG),
    "/feed": ("application/rss+xml", RSS),
    "/pdf/a": ("application/pdf", PDF),
    "/t": ("application/octet-stream", b"plain data\n"),
}

# a folder URL is not probed, so its redirect check names a new page that warns
REDIRECTS = {"/moved": "/about", "/moved2/": "/forum2.php"}


def route(path):
    """(status, type, body) for a request path, or a Location for a 3xx."""
    if path == "/a" and SWITCH and os.path.exists(SWITCH):
        return 200, "application/pdf", PDF
    switched = bool(SWITCH) and os.path.exists(SWITCH)
    if path == "/b" and not switched:
        return 200, "application/pdf", PDF
    if path == "/c" and switched:
        return 301, "/c2", None
    if path in REDIRECTS:
        return 301, REDIRECTS[path], None
    if path in PAGES:
        title, links, head = PAGES[path]
        return 200, "text/html", page(title, links, head)
    if path in FILES:
        return (200,) + FILES[path]
    return 404, "text/html", page("not found")


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, fmt, *args):
        pass

    def log(self, code):
        sys.stderr.write("REQ %s %s %d\n" % (self.command, self.path, code))
        sys.stderr.flush()

    def do_HEAD(self):
        self.do_GET(head=True)

    def do_GET(self, head=False):
        code, a, body = route(self.path.split("?")[0])
        if code == 301:
            self.send_response(code)
            self.send_header("Location", a)
            self.send_header("Content-Length", "0")
            self.end_headers()
            self.log(code)
            return
        etag = '"%s"' % hashlib.md5(body).hexdigest()
        if code == 200 and self.headers.get("If-None-Match") == etag:
            self.send_response(304)
            self.send_header("ETag", etag)
            self.end_headers()
            self.log(304)
            return
        self.send_response(code)
        self.send_header("Content-Type", a)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("ETag", etag)
        self.send_header("Last-Modified", "Mon, 07 Dec 2026 10:00:00 GMT")
        self.end_headers()
        if not head:
            self.wfile.write(body)
        self.log(code)


class Server(ThreadingHTTPServer):
    request_queue_size = 32  # BSD/macOS drop connections at Python's default 5


# The shell greps these lines anchored, and a native python writes CRLF.
sys.stdout.reconfigure(newline="\n")
sys.stderr.reconfigure(newline="\n")

srv = Server(("127.0.0.1", 0), H)
print("PORT %d" % srv.server_address[1], flush=True)
srv.serve_forever()
