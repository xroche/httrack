#!/usr/bin/env python3
"""Peers that accept a connection and never complete a TLS handshake (#607).

Modes: "direct" stalls the handshake straight away; "proxy <secs>" answers a
CONNECT after <secs> before stalling, so the handshake starts on a clock the
connect has already eaten into; "flood <secs>" answers the ClientHello with a
TLS 1.2 ServerHello, then <secs> of records that a client skips;
"tickets <pem>" completes a TLS 1.3 handshake, then sends session tickets
without end and never any data.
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

# One byte of an empty HelloRequest, which a TLS 1.2 client mid-handshake
# ignores. OpenSSL 4 rejects it before a ServerHello, so one goes first.
HELLO_REQUEST_BYTE = b"\x16\x03\x03\x00\x01\x00"


def recv_exact(conn, n):
    data = b""
    while len(data) < n:
        chunk = conn.recv(n - len(data))
        if not chunk:
            raise OSError("peer closed")
        data += chunk
    return data


def server_hello(client_hello):
    """A TLS 1.2 ServerHello picking the first TLS 1.2 suite offered."""
    sid_len = client_hello[38]
    pos = 39 + sid_len
    n = int.from_bytes(client_hello[pos : pos + 2], "big")
    offered = [client_hello[i : i + 2] for i in range(pos + 2, pos + 2 + n, 2)]
    # 0x13xx are TLS 1.3 suites, 0x00ff and 0x5600 are signals, not suites
    suite = next(c for c in offered if c[0] != 0x13 and c not in (b"\0\xff", b"V\0"))
    renego = b"\xff\x01\x00\x01\x00"  # OpenSSL refuses a server without it
    body = b"\x03\x03" + os.urandom(32) + b"\x00" + suite + b"\x00"
    body += len(renego).to_bytes(2, "big") + renego
    msg = b"\x02" + len(body).to_bytes(3, "big") + body
    return b"\x16\x03\x03" + len(msg).to_bytes(2, "big") + msg


def flood(conn, secs):
    end = time.monotonic() + secs
    try:
        header = recv_exact(conn, 5)
        hello = recv_exact(conn, int.from_bytes(header[3:5], "big"))
        conn.sendall(server_hello(hello))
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
        # OpenSSL sends them all before any data. 2**31 overflows a Windows long.
        delay.num_tickets = 2**31 - 1
        delay.options |= ssl.OP_NO_TICKET  # stateful ones outpace the client
        serve = tickets
    srv, port = bind_ephemeral()
    sys.stdout.reconfigure(newline="\n")  # Windows would emit \r\n
    print("PORT %d" % port, flush=True)
    while True:
        conn, _ = srv.accept()
        threading.Thread(target=serve, args=(conn, delay), daemon=True).start()


main()
