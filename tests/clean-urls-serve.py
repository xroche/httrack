#!/usr/bin/env python3
"""Serve a --clean-urls mirror as a static web server would (#2784).

clean-urls-serve.py serve DIR   prints "PORT <n>", then serves DIR
clean-urls-serve.py get PORT PATH...
                                prints "PATH STATUS[>STATUS] WHAT" per path,
                                following one redirect; WHAT is the page's
                                <h1>, "pdf", or "-"
clean-urls-serve.py dead DIR    prints "FILE LINK" per relative link of a
                                saved page that names no file under DIR,
                                or per refresh to the page itself
"""

import functools
import http.client
import os
import re
import sys
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer


class Quiet(SimpleHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass


class Server(ThreadingHTTPServer):
    request_queue_size = 32  # BSD/macOS drop connections at Python's default 5


def serve(root):
    handler = functools.partial(Quiet, directory=root)
    srv = Server(("127.0.0.1", 0), handler)
    print("PORT %d" % srv.server_address[1], flush=True)
    srv.serve_forever()


def fetch(port, path):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=30)
    conn.request("GET", path)
    resp = conn.getresponse()
    body = resp.read()
    conn.close()
    return resp.status, resp.getheader("Location"), body


def what(body):
    if body.startswith(b"%PDF"):
        return "pdf"
    m = re.search(rb"<h1>([^<]*)</h1>", body)
    return m.group(1).decode() if m else "-"


def get(port, paths):
    for path in paths:
        status, location, body = fetch(port, path)
        chain = str(status)
        if status in (301, 302) and location:
            status, location, body = fetch(port, location)
            chain += ">%d" % status
        print("%s %s %s" % (path, chain, what(body) if status == 200 else "-"))


LINK = re.compile(rb'(?:href|src)="([^"]*)"|URL=([^"]*)"', re.I)


def dead(root):
    for top, dirs, files in os.walk(root):
        dirs[:] = sorted(d for d in dirs if d != "hts-cache")
        for name in sorted(files):
            if not name.endswith(".html"):
                continue
            page = os.path.join(top, name)
            with open(page, "rb") as f:
                body = f.read()
            for m in LINK.finditer(body):
                link = (m.group(1) or m.group(2)).decode("latin-1")
                path = link.split("#")[0].split("?")[0]
                if path == "" or re.match(r"^[a-zA-Z][a-zA-Z0-9+.-]*:|/", path):
                    continue
                target = os.path.join(top, path)
                if path.endswith("/"):
                    target = os.path.join(target, "index.html")
                refresh = m.group(2) is not None
                if not os.path.isfile(target) or (
                    refresh and os.path.samefile(target, page)
                ):
                    print("%s %s" % (os.path.relpath(page, root), link))


sys.stdout.reconfigure(newline="\n")
if sys.argv[1] == "serve":
    serve(sys.argv[2])
elif sys.argv[1] == "dead":
    dead(sys.argv[2])
else:
    get(int(sys.argv[2]), sys.argv[3:])
