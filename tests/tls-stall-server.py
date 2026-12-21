#!/usr/bin/env python3
"""Peers that accept a connection and never complete a TLS handshake (#607).

Modes: "direct" stalls the handshake straight away; "proxy <secs>" answers a
CONNECT after <secs> before stalling, so the handshake starts on a clock the
connect has already eaten into; "flood <secs>" replies to the ClientHello with
<secs> of records that a client skips; "tickets <pem>" completes a TLS 1.3
handshake, then sends session tickets without end and never any data.
Prints "PORT <n>" once listening.
Usage: tls-stall-server.py [direct | proxy <secs> | flood <secs> | tickets <pem>]
"""
import os
import ssl
import sys
import threading
import time

# python3 -P (PYTHONSAFEPATH) drops the script's own directory from sys.path
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from proxytestlib import bind_ephemeral  # noqa: E402

held = []  # keep every socket open: a close would fail the handshake outright

# One byte of an empty HelloRequest, which a client mid-handshake ignores.
HELLO_REQUEST_BYTE = b"\x16\x03\x03\x00\x01\x00"


def flood(conn, secs):
    conn.recv(4096)  # the ClientHello
    end = time.monotonic() + secs
    try:
        while time.monotonic() < end:
            conn.sendall(HELLO_REQUEST_BYTE * 10000)
    except OSError:
        pass  # the client hung up first
    held.append(conn)


def tickets(conn, ctx):
    try:
        ctx.wrap_socket(conn, server_side=True)  # the tickets go out in here
    except OSError:
        pass  # the client hung up first
    held.append(conn)


def stall(conn, delay):
    if delay is not None:
        rfile = conn.makefile("rb")
        while rfile.readline() not in (b"\r\n", b"\n", b""):
            pass
        time.sleep(delay)
        conn.sendall(b"HTTP/1.0 200 Connection established\r\n\r\n")
    held.append(conn)


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "direct"
    delay = float(sys.argv[2]) if mode in ("proxy", "flood") else None
    serve = flood if mode == "flood" else stall
    if mode == "tickets":
        delay = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        delay.load_cert_chain(sys.argv[2])
        delay.minimum_version = ssl.TLSVersion.TLSv1_3
        delay.num_tickets = 2**31  # OpenSSL sends them all before any data
        delay.options |= ssl.OP_NO_TICKET  # stateful ones outpace the client
        serve = tickets
    srv, port = bind_ephemeral()
    sys.stdout.reconfigure(newline="\n")  # Windows would emit \r\n
    print("PORT %d" % port, flush=True)
    while True:
        conn, _ = srv.accept()
        threading.Thread(target=serve, args=(conn, delay), daemon=True).start()


main()
