#!/usr/bin/env python3
"""Serve a --clean-urls mirror as a static web server would (#2784).

clean-urls-serve.py serve DIR   prints "PORT <n>", then serves DIR
clean-urls-serve.py get PORT PATH...
                                prints "PATH STATUS[>STATUS] WHAT" per path,
                                following one redirect; WHAT is the page's
                                <h1>, "pdf", or "-"
"""

import functools
import http.client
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


sys.stdout.reconfigure(newline="\n")
if sys.argv[1] == "serve":
    serve(sys.argv[2])
else:
    get(int(sys.argv[2]), sys.argv[3:])
