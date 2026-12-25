"""Shared pieces of the small single-purpose test servers in tests/."""

import sys
from http.server import ThreadingHTTPServer

PDF = b"%PDF-1.4\n%fixture\n1 0 obj<<>>endobj\ntrailer<<>>\n%%EOF\n"


class Server(ThreadingHTTPServer):
    request_queue_size = 32  # BSD/macOS drop connections at Python's default 5


def page(title, links=(), head=""):
    """Return an HTML page titled TITLE that links every URL in LINKS."""
    body = "".join('<a href="%s">%s</a>\n' % (u, u) for u in links)
    return (
        "<html><head><title>%s</title>%s</head><body><h1>%s</h1>\n%s"
        "</body></html>\n" % (title, head, title, body)
    ).encode()


def serve(handler, tls=None):
    """Serve HANDLER on a free loopback port, announced as "PORT n" on stdout.

    TLS is the path of one PEM file holding the key and the certificate.
    """
    # The shell greps these lines anchored, and a native python writes CRLF.
    sys.stdout.reconfigure(newline="\n")
    sys.stderr.reconfigure(newline="\n")
    srv = Server(("127.0.0.1", 0), handler)
    if tls:
        import ssl

        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(certfile=tls)
        srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    print("PORT %d" % srv.server_address[1], flush=True)
    srv.serve_forever()
