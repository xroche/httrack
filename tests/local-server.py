#!/usr/bin/env python3
"""Self-contained local web server for httrack's crawl tests.

Serves static fixtures from a docroot plus a handful of dynamic endpoints
(cookies, ...) so httrack can be exercised over loopback, deterministically and
offline, instead of crawling the live ut.httrack.com.

Binds to an ephemeral port (port 0) and prints the chosen port to stdout as
"PORT <n>\n" so a launcher can discover it. Pass --tls to wrap the socket with
the shipped self-signed test cert; httrack does not verify certs, so no CA
trust plumbing is needed.

stdlib only (http.server + ssl) -- no new build or runtime dependency.
"""

import argparse
import base64
import gzip
import hashlib
import os
import re
import socket
import socketserver
import struct
import sys
import threading
import time
import zlib
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import quote, unquote, unquote_to_bytes, urlsplit

# Cookie chain replicated from the old ut/cookies/*.php fixtures.
COOKIE_PATH = "/cookies/"
COOKIES = {
    "cat": "dog",
    "cake": "is a lie!",
    "badger": "mushroom, with 'ants'",
}

PAGE = """<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.0 Transitional//EN"
\t"http://www.w3.org/TR/xhtml1/DTD/xhtml1-transitional.dtd">
<html xmlns="http://www.w3.org/1999/xhtml" lang="en">
<head>
\t<meta http-equiv="Content-Type" content="text/html; charset=utf-8" />
\t<title>Sample test</title>
</head>
<body>
{body}
</body>
</html>
"""


# --- ut.httrack.com test pages, served offline ------------------------------


def ut_page(charset, body):
    meta = b""
    if charset:
        meta = b'<meta http-equiv="Content-Type" content="text/html; charset=%s" />'
        meta %= charset
    return b"<html><head>" + meta + b"</head><body>\n" + body + b"</body></html>\n"


def ut_links(*links):
    out = b""
    for link in links:
        href, charset = link if isinstance(link, tuple) else (link, None)
        attr = b' charset="%s"' % charset if charset else b""
        out += b'<a href="%s"%s>link</a><br />\n' % (href, attr)
    return out


UT_PAGES = {
    "/unicode-links/utf8.html": ut_page(
        b"utf-8",
        ut_links(
            b"caf\xc3\xa9.html?v=1",
            b"caf&eacute;.html?v=2",
            b"caf&#xe9;.html?v=3",
            b"caf%c3%a9.html?v=4",
            (b"caf&eacute;.html?v=5", b"iso-8859-1"),
            (b"caf%a9.html?v=6", b"iso-8859-1"),
            b"caf\xc3\xa9.html?v=1&what=caf\xc3\xa9",
            b"caf&eacute;.html?v=2&what=caf&eacute;",
            b"caf&#xe9;.html?v=3&what=caf&#xe9;",
            b"caf%c3%a9.html?v=4&what=caf%c3%a9",
        ),
    ),
    "/unicode-links/default.html": ut_page(
        None,
        ut_links(
            b"caf\xc3\xa9.html?v=1",
            b"caf&eacute;.html?v=2",
            b"caf&#xe9;.html?v=3",
            b"caf%c3%a9.html?v=4",
            b"caf%e9.html?v=5",
            b"caf\xc3\xa9.html?v=1&what=caf\xc3\xa9",
            b"caf&eacute;.html?v=2&what=caf&eacute;",
            b"caf&#xe9;.html?v=3&what=caf&#xe9;",
            b"caf%c3%a9.html?v=4&what=caf%c3%a9",
            b"caf%e9.html?v=5&what=caf%e9",
        ),
    ),
    "/unicode-links/iso88591.html": ut_page(
        b"iso-8859-1",
        ut_links(
            b"caf\xe9.html?v=1",
            b"caf&eacute;.html?v=2",
            b"caf&#xe9;.html?v=3",
            b"caf%c3%a9.html?v=4",
            b"caf%a9.html?v=5",
            b"caf\xe9.html?v=1&what=caf\xe9",
            b"caf&eacute;.html?v=2&what=caf&eacute;",
            b"caf&#xe9;.html?v=3&what=caf&#xe9;",
            b"caf%c3%a9.html?v=4&what=caf%c3%a9",
            b"caf%a9.html?v=5&what=caf%a9",
        ),
    ),
    "/unicode-links/gb18030.html": ut_page(
        b"gb18030",
        ut_links(
            b"caf\xa8\xa6.html?v=1",
            b"caf&eacute;.html?v=2",
            b"caf&#xe9;.html?v=3",
            b"caf%c3%a9.html?v=4",
            b"caf%a9.html?v=5",
            b"caf%a8%a6.html?v=6",
            b"caf\xa8\xa6.html?v=1&what=caf\xa8\xa6",
            b"caf&eacute;.html?v=2&what=caf&eacute;",
            b"caf&#xe9;.html?v=3&what=caf&#xe9;",
            b"caf%c3%a9.html?v=4&what=caf%c3%a9",
            b"caf%a9.html?v=5&what=caf%a9",
            b"caf%a8%a6.html?v=6&what=caf%a8%a6",
        ),
    ),
    # @UT@ becomes ut.invalid:<port>, a host only the test's resolve pin knows
    "/unicode-links/idna.html": ut_page(
        b"utf-8",
        ut_links(
            b"http://xn--caf-dma.@UT@/unicode-links/caf&eacute;.html?v=1",
            b"http://caf\xc3\xa9.@UT@/unicode-links/caf\xc3\xa9.html?v=2",
            b"http://caf&eacute;.@UT@/unicode-links/caf\xc3\xa9.html?v=3",
            b"http://caf&#xe9;.@UT@/unicode-links/caf\xc3\xa9.html?v=4",
            b"http://caf%c3%e9.@UT@/unicode-links/caf\xc3\xa9.html?v=5",
        ),
    ),
    "/unicode-links/idna_bogus.html": ut_page(
        b"utf-8",
        ut_links(
            b"http://caf\xc3\xa9.@UT@/unicode-links/caf\xc3\xa9.html?v=2",
            b"http://caf\xe9.@UT@/unicode-links/caf\xe9.html?v=2",
            b"http://caf\xe9aulait.@UT@/unicode-links/caf\xe9.html?v=2",
            b"http://caf%e9.@UT@/unicode-links/caf\xe9.html?v=5",
        ),
    ),
    "/parsing/escaping.html": ut_page(
        b"utf-8",
        ut_links(
            b"foo+bar+plus.html?v=1",
            b"foo%20bar.html?v=2",
            b"foo bar.html?v=3",
            b"foo&#x20;bar.html?v=4",
            b"foo&#32;bar.html?v=5",
            b"foo%2Bbar%2bplus.html?v=1",
            b"foo bar.html?v=2",
            b"foo%20bar.html?v=3",
            b"foo bar.html?v=4",
            b"foo bar.html?v=5",
        ),
    ),
    # a '#' escaped as %23 belongs to the file name, a bare one starts a fragment
    "/parsing/escaping2.html": ut_page(
        b"utf-8",
        ut_links(
            b"foo%20bar.html",
            b"foo bar.html",
            b"foo&#x20;bar.html",
            b"foo&#32;bar.html",
            b"++foo++bar++plus++.html",
            b"%2B%2Bfoo%2B%2Bbar%2B%2Bplus%2B%2B.html",
            b"foo%23bar%23.html",
            b"foo%23bar%23.html#v=1",
            b"foo%23bar%23.html#v=2",
            b"foo#bar#.html?v=1",
            b"foo%23bar%23.html%23;v=1",
        ),
    ),
    "/parsing/events.html": ut_page(
        b"utf-8",
        b"<img onMouseOver=\"src='fade.gif?v=1'\" onMouseOut=\"src='back.gif?v=2'\"\n"
        b"alt='Home' src='fade2.gif?v=3'>\n",
    ),
    "/parsing/background-image.html": ut_page(
        b"utf-8", b'<script src="background-image.css" />\nHi!\n'
    ),
    "/parsing/javascript.html": ut_page(
        b"utf-8",
        b'<script language="javascript">\n<!--\n'
        b"function load() { document.foo.src = 'back.gif'; }\n"
        b"function unload() { document.foo.src = 'fade.gif'; }\n"
        b"// -->\n</script>\n"
        b'<img src="" alt="image 1" id="foo" onMouseOver="unload()" />\n',
    ),
    # no extension, so only the .src assignment makes this a link
    "/parsing/jssrc.html": ut_page(b"utf-8", b"<script>img.src='srconly';</script>\n"),
    "/parsing/percent.html": ut_page(
        b"utf-8", ut_links(b"caf%C3%A9.html", b"caf\xc3\xa9.html")
    ),
    # four spellings of U+00A0; the plain-space "foo bar.html" also exists
    "/parsing/nbsp.html": ut_page(
        b"utf-8",
        ut_links(
            b"foo&nbsp;bar.html",
            b"foo&NonBreakingSpace;bar.html",
            b"foo&#160;bar.html",
            b"foo%C2%A0bar.html",
        ),
    ),
    "/parsing/background-image.css": b"#header {\n"
    b"\tbackground-image:url(fade.gif);\n}\n",
    # 0 to 1920 accented characters in the query, so the longer links overflow
    "/overflow/longquerywithaccents.php": b"".join(
        b'<a href="notfound.html?count=%d&id=%s">Click</a><br />\r\n'
        % (n, b"\xc3\xa9" * n)
        for n in range(0, 2048, 128)
    ),
}
UT_TYPES = {".css": "text/css", ".gif": "image/gif", ".php": "text/html; charset=UTF-8"}
# Leaf files that exist on the site; any other name answers 404.
UT_LEAVES = {
    b"/unicode-links/caf\xc3\xa9.html",
    b"/parsing/foo bar.html",
    b"/parsing/foo\xc2\xa0bar.html",
    b"/parsing/foo+bar+plus.html",
    b"/parsing/++foo++bar++plus++.html",
    b"/parsing/foo#bar#.html",
    b"/parsing/srconly",
    b"/parsing/caf\xc3\xa9.html",
    b"/parsing/back.gif",
    b"/parsing/fade.gif",
    b"/parsing/fade2.gif",
}


# --- /big/ seeded pseudo-site (36_local-bigcrawl) ---------------------------
# Deterministic ~360-file tree; bodies derive from sha256(BIG_SEED, name) so
# every run serves identical content and the test pins exact counts.
BIG_SEED = "bigcrawl-lite-1"
BIG_PAGES = 96
BIG_FANOUT = 4
# Fixed validator: a matching If-Modified-Since gets 304, so the update pass
# revalidates instead of re-downloading.
BIG_LASTMOD = "Mon, 01 Jan 2024 00:00:00 GMT"

BIG_CTYPES = {
    "html": "text/html",
    "css": "text/css",
    "js": "application/x-javascript",
    "png": "image/png",
    "gif": "image/gif",
    "jpg": "image/jpeg",
    "webp": "image/webp",
    "pdf": "application/pdf",
    "woff2": "font/woff2",
    "mp4": "video/mp4",
    "webm": "video/webm",
    "mp3": "audio/mpeg",
    "vtt": "text/vtt",
    "xml": "text/xml",
    "svg": "image/svg+xml",
    "jar": "application/java-archive",
    "bin": "application/octet-stream",
}

# Honest magic bytes per claimed type so the #478 sniff never contests.
BIG_MAGIC = {
    "png": b"\x89PNG\r\n\x1a\n",
    "gif": b"GIF89a",
    "jpg": b"\xff\xd8\xff\xe0",
    "webp": b"RIFF\x10\x27\x00\x00WEBPVP8 ",
    "pdf": b"%PDF-1.4\n",
    "woff2": b"wOF2",
    "mp4": b"\x00\x00\x00\x18ftypmp42",
    "webm": b"\x1a\x45\xdf\xa3",
    "mp3": b"ID3\x04\x00\x00\x00\x00\x00\x00",
    "jar": b"PK\x03\x04",
}


def big_blob(name, size):
    out = b""
    n = 0
    while len(out) < size:
        out += hashlib.sha256(f"{BIG_SEED}/{name}/{n}".encode()).digest()
        n += 1
    return out[:size]


# A chunked body declares no length, so the -m ceiling has to be tested against
# the running total of the chunks the server announces (#1708).
CHUNKCAP_LIMIT = 5000
CHUNKCAP_BIN = "application/octet-stream"
CHUNKCAP_HTML = "text/html; charset=utf-8"
MAXCLOSE_LIMIT = 200000


def chunkcap_body(marker, size):
    head = b"CHUNKCAP-" + marker + b"\n"
    return (head + b"abcdefgh" * (size // 8 + 1))[:size]


OVERSIZE_LIMIT = 100000


def oversize_body(marker):
    head = b"<!-- " + marker + b' --><a href="hidden.html">hidden</a>\n'
    return head + b"<p>" + b"oversize " * (OVERSIZE_LIMIT // 9 * 3) + b"</p>\n"


def big_asset(name):
    ext = name.rsplit(".", 1)[-1]
    size = 200 + int(hashlib.sha256(name.encode()).hexdigest(), 16) % 3800
    raw = big_blob(name, size)
    if ext in ("css", "js", "txt"):
        return b"/* " + raw.hex().encode() + b" */"
    return BIG_MAGIC.get(ext, b"") + raw


def big_html(title, inner):
    page = (
        "<!DOCTYPE html><html><head><title>%s</title></head><body>\n%s\n</body></html>"
        % (
            title,
            inner,
        )
    )
    return page.encode()


def _hexfill(name):
    return big_blob(name, 160).hex()


HOME = '<a href="/big/index.html">home</a>'

BIG_TEXT_ASSETS = {
    "site.css": (
        "body { background: url(bg.png); } /* %s */" % _hexfill("site.css"),
        "text/css",
    ),
    "print.css": ("p { margin: 0; } /* %s */" % _hexfill("print.css"), "text/css"),
    "blk.css": (
        '@import "blk2.css";\n'
        '@font-face { font-family: big; src: local("Nope Sans"), '
        'url(font.woff2) format("woff2"); }\n'
        "/* %s */" % _hexfill("blk.css"),
        "text/css",
    ),
    # Absolute url() must come back relative after the rewrite (test greps it);
    # the \/ escapes collapse to an already-linked URL if taken literally.
    "blk2.css": (
        "body { background: url(/big/a/blk2-bg.png); }\n"
        "i { background: url(/big\\/a\\/bg.png); }\n"
        "/* %s */" % _hexfill("blk2.css"),
        "text/css",
    ),
    # .open() grabs its first arg only (a method there is rejected, #218), so
    # the window.open single-URL form is the token-detected shape.
    "app.js": (
        'var im = new Image(); im.src = "/big/a/js-img.png";\n'
        'function pop() { window.open("/big/a/js-data.bin"); }\n'
        "// %s\n" % _hexfill("app.js"),
        "application/x-javascript",
    ),
    "heavy.js": (
        'var h = new Image(); h.src = "/big/a/js1.png";\n'
        'function nav() { location.href = "/big/p/1.html"; }\n'
        'function pop() { window.open("/big/a/js2.bin"); }\n'
        "// %s\n" % _hexfill("heavy.js"),
        "application/x-javascript",
    ),
    # text/javascript is scanned like the legacy spelling, so this one lands.
    "modern.js": (
        'var d = new Image(); d.src = "/big/a/js3.png";\n',
        "text/javascript",
    ),
    "subs.vtt": ("WEBVTT\n\n00:00.000 --> 00:01.000\nbig\n", "text/vtt"),
    "logo.svg": (
        '<svg xmlns="http://www.w3.org/2000/svg" width="4" height="4">'
        '<image href="ref.png" width="4" height="4"/></svg>',
        "image/svg+xml",
    ),
}


def _fam_feeds(port):
    return (
        '<link rel="alternate" type="application/rss+xml" href="/big/f12/rss.xml">'
        '<a href="/big/f12/atom.xml">atom</a>'
        '<a href="/big/f12/sitemap.xml">sitemap</a>'
    )


def _fam_plain(port):
    return (
        '<a href="../f1/one.html">one</a>'
        '<a href="./two.html">two</a>'
        '<a href="../../big/f1/tri.html">tri</a>'
        '<a href="/big/f1/abs.html">abs</a>'
        '<a href="/big/f1/list.html">list</a>'
        '<a href="/big/f1/list.html?page=2">p2</a>'
        '<a href="/big/f1/list.html?page=3&amp;sort=asc">p3</a>'
        '<a href="/big/f1/dir">dir</a>'
        '<a href="">self</a><a href="#">frag</a>'
        '<a href="mailto:big@example.com">mail</a>'
        '<a href="tel:+15551234">tel</a>'
        '<a href="data:text/plain;base64,aGk=">data</a>'
    )


def _fam_srcset(port):
    return (
        '<img src="/big/a/f2-base.png">'
        '<img srcset="/big/a/f2-1x.png 1x, /big/a/f2-2x.png 2x"'
        ' src="/big/a/f2-base.png">'
        '<img data-srcset="/big/a/f2-1x.png 1x, /big/a/f2-2x.png 2x"'
        ' src="/big/a/f2-base.png" loading="lazy">'
        '<picture><source type="image/webp" srcset="/big/a/f2-alt.webp">'
        '<img src="/big/a/f2-base.png"></picture>'
    )


def _fam_media(port):
    return (
        '<video src="/big/a/clip.mp4" poster="/big/a/poster.jpg">'
        '<source src="/big/a/clip.webm" type="video/webm">'
        '<track src="/big/a/subs.vtt" kind="subtitles" srclang="en">'
        "</video>"
        '<audio><source src="/big/a/tune.mp3" type="audio/mpeg"></audio>'
    )


def _fam_css(port):
    # image-set with descriptors is a proven-safe decoy (engine-surface §6).
    return (
        '<link rel="stylesheet" href="/big/a/print.css" media="print">'
        '<div style="background:url(/big/a/attr-bg.png)">styled</div>'
        '<style>@import "/big/a/blk.css"; h1 { background: url(/big/a/blk-bg.gif); }'
        ' h2 { background-image: image-set("/big/x/is1.png" 1x, "/big/x/is2.png" 2x); }'
        "</style>"
    )


def _fam_js(port):
    # The concatenated string is rejected by the scanner (no single literal).
    return (
        '<script src="/big/a/heavy.js"></script>'
        '<script src="/big/a/modern.js"></script>'
        "<script>document.write('<a href=\"/big/f5/dw.html\">dw</a>');\n"
        'var nope = "xx-" + "/big/x/concat.html";</script>'
    )


def _fam_meta(port):
    # Extensionless decoy targets stay unfetchable even if the aggressive
    # parser fires (no known extension, no scheme: rejected in every state).
    return (
        '<meta http-equiv="refresh" content="2;URL=/big/f6/refreshed.html">'
        '<a href="/big/f6/based.html">based</a>'
        '<meta property="og:image" content="/big/x/og">'
        '<meta name="twitter:image" content="/big/x/tw">'
        '<script type="application/ld+json">'
        '{"@type": "Thing", "image": "/big/x/jsonld.png"}</script>'
    )


def _fam_legacy(port):
    # Comma-valued applet archive is rejected whole by the engine (decoy).
    return (
        '<a href="/big/f7/frames.html">frames</a>'
        '<img src="/big/a/map.gif" usemap="#m">'
        '<map name="m">'
        '<area shape="rect" coords="0,0,9,9" href="/big/f7/area.html"></map>'
        '<embed src="/big/a/e.pdf" type="application/pdf" width="9" height="9">'
        '<object data="/big/a/o.pdf" type="application/pdf"></object>'
        '<applet archive="/big/x/aj.jar,/big/x/bj.jar" width="1" height="1"></applet>'
    )


def _fam_svg(port):
    return (
        '<svg width="9" height="9">'
        '<image href="/big/a/svg-in.png" width="4" height="4"/>'
        '<use xlink:href="#icon"/></svg>'
        '<img src="/big/a/logo.svg">'
    )


def _fam_i18n(port):
    return (
        '<a href="/big/f9/caf%C3%A9.html">cafe</a>'
        '<a href="/big/f9/latin1.html">latin1</a>'
        '<a href="/big/f9/metaonly.html">meta</a>'
        '<a href="/big/f9/bom.html">bom</a>'
    )


def _fam_http(port):
    return (
        '<a href="/big/r/hop1">chain</a>'
        '<a href="/big/r/get42">get42</a>'
        '<a href="/big/d/01">d01</a>'
        '<a href="/big/d/02">d02</a>'
        '<a href="/big/f10/empty.html">empty</a>'
        '<a href="/big/d/dl">dl</a>'
    )


def _fam_forms(port):
    # GET form action is rewritten but never fetched; formaction/ping are
    # outside the attribute tables (decoys).
    return (
        '<form action="/big/x/form-target.html" method="get">'
        '<input type="text" name="q">'
        '<input type="image" src="/big/a/btn.png" alt="go"></form>'
        '<a href="/big/f11/page.html">bare</a>'
        '<a href="/big/f11/page.html?utm_source=news&amp;utm_medium=mail">utm</a>'
        '<a href="/big/f11/sess.html?PHPSESSID=deadbeef123">sess</a>'
        '<button formaction="/big/x/formact">go</button>'
        '<a href="/big/f11/page.html" ping="/big/x/ping">ping</a>'
    )


BIG_FAMILIES = [
    _fam_feeds,
    _fam_plain,
    _fam_srcset,
    _fam_media,
    _fam_css,
    _fam_js,
    _fam_meta,
    _fam_legacy,
    _fam_svg,
    _fam_i18n,
    _fam_http,
    _fam_forms,
]


def big_link(m, style):
    return ["%d.html" % m, "../p/%d.html" % m, "/big/p/%d.html" % m][style]


def big_page(n, port):
    style = n % 3
    home = ["../index.html", "/big/index.html", "../index.html"][style]
    parts = ['<a href="%s">home</a>' % home]
    if n > 0:
        parts.append('<a href="%s">up</a>' % big_link((n - 1) // BIG_FANOUT, style))
    for c in range(n * BIG_FANOUT + 1, n * BIG_FANOUT + BIG_FANOUT + 1):
        if c < BIG_PAGES:
            parts.append('<a href="%s">p%d</a>' % (big_link(c, style), c))
    parts.append('<link rel="stylesheet" href="/big/a/site.css">')
    parts.append('<script src="/big/a/app.js"></script>')
    exts = ["png", "gif", "jpg"]
    ia = "/big/a/i%da.%s" % (n, exts[n % 3])
    ib = "/big/a/i%db.%s" % (n, exts[(n + 1) % 3])
    # Rotate the second-image construct across deterministic table attributes.
    con = n % 4
    if con == 0:
        parts.append('<img src="%s"><img src="%s">' % (ia, ib))
    elif con == 1:
        parts.append(
            '<img src="%s"><table background="%s"><tr><td>t</td></tr></table>'
            % (ia, ib)
        )
    elif con == 2:
        parts.append('<img src="%s"><img src="%s" data-src="%s">' % (ia, ia, ib))
    else:
        parts.append(
            '<img src="%s" loading="lazy"><video poster="%s"></video>' % (ia, ib)
        )
    parts.append(BIG_FAMILIES[n % 12](port))
    return big_html("p%d" % n, "\n".join(parts))


def big_index(port):
    return big_html(
        "big index",
        '<link rel="stylesheet" href="/big/a/site.css">'
        '<script src="/big/a/app.js"></script>'
        '<a href="p/0.html">root</a>'
        '<img src="/big/a/d1/d2/d3/d4/d5/d6/d7/d8/deep.png">'
        '<a href="/big/f1/long.html?x=%s">long</a>'
        '<a href="/big/f1/gzok.html">gzok</a>'
        '<a href="/big/f1/gzid.html">gzid</a>'
        '<a href="//127.0.0.1:%d/big/f1/protorel.html">protorel</a>'
        '<a href="http://127.0.0.1:%d/big/f1/abshost.html">abshost</a>'
        '<a href="/big/e/404.html">e404</a>'
        '<a href="/big/e/410.html">e410</a>'
        '<a href="/big/e/500.html">e500</a>'
        '<a href="/big/e/gztrunc.html">gzt</a>'
        '<a href="?">query</a>' % ("a" * 900, port, port),
    )


BIG_REDIRECTS = {
    "/big/r/hop1": (301, "/big/r/hop2"),
    "/big/r/hop2": (302, "/big/f10/land.html"),
    "/big/r/get42": (301, "/big/a/doc.pdf"),
    "/big/f1/dir": (301, "/big/f1/dir/"),
}

BIG_SIMPLE_PAGES = {
    "/big/p/two.html": "dot-slash target",
    "/big/f1/one.html": "one",
    "/big/f1/tri.html": "tri",
    "/big/f1/abs.html": "abs",
    "/big/f1/dir/": "dir index",
    "/big/f1/long.html": "long",
    "/big/f1/gzok.html": "gzok",
    "/big/f1/gzid.html": "gzid",
    "/big/f1/protorel.html": "protorel",
    "/big/f1/abshost.html": "abshost",
    "/big/f5/dw.html": "dw target",
    "/big/f6/refreshed.html": "refreshed",
    "/big/f6/sub/leaf.html": "leaf",
    "/big/f7/fa.html": "frame a",
    "/big/f7/fb.html": "frame b",
    "/big/f7/fn.html": "noframes",
    "/big/f7/area.html": "area",
    "/big/f10/land.html": "landed",
    "/big/f11/page.html": "the page",
    "/big/f11/sess.html": "the sess page",
}

# Extensionless downloads: name resolution is wire-type driven (#478 contract).
BIG_DOWNLOADS = {
    "/big/d/01": ("pdf", None),
    "/big/d/02": ("png", None),
    "/big/d/dl": ("pdf", 'attachment; filename="named.pdf"'),
}


def _big_rss(port):
    # purl.org marker makes the feed parse; item URLs are already-linked pages.
    return (
        '<?xml version="1.0"?>\n'
        '<rss version="2.0" xmlns:content="http://purl.org/rss/1.0/modules/content/">\n'
        "<channel><title>big</title><link>http://127.0.0.1:%d/big/index.html</link>\n"
        "<item><title>i1</title><link>http://127.0.0.1:%d/big/p/1.html</link>\n"
        '<enclosure url="http://127.0.0.1:%d/big/p/2.html" type="text/html"/></item>\n'
        "</channel></rss>\n" % (port, port, port)
    ).encode()


def _big_atom(port):
    # No purl marker: emitted verbatim, its URL must never be fetched.
    return (
        '<?xml version="1.0"?>\n'
        '<feed xmlns="http://www.w3.org/2005/Atom"><title>big</title>\n'
        "<entry><title>e1</title>"
        '<link href="http://127.0.0.1:%d/big/x/atom-only.html"/>'
        "</entry></feed>\n" % port
    ).encode()


def _big_sitemap(port):
    return (
        '<?xml version="1.0"?>\n'
        '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n'
        "<url><loc>http://127.0.0.1:%d/big/x/sitemap-only.html</loc></url>\n"
        "</urlset>\n" % port
    ).encode()


DEEPDIR = "/trickle/deep/a-long-directory-segment/another-long-segment"


class Handler(SimpleHTTPRequestHandler):
    # a docroot page whose charset only the HTTP header declares
    extensions_map = {
        **SimpleHTTPRequestHandler.extensions_map,
        ".jis": "text/html; charset=ISO-2022-JP",
        ".l1": "text/html; charset=ISO-8859-1",
        ".u16be": "text/html; charset=UTF-16BE",
        ".gbk": "text/html; charset=GBK",
        ".uhc": "text/html; charset=UHC",
        ".w1252": "text/html; charset=windows-1252",
        ".cp1255": "text/html; charset=windows-1255",
        # FreeBSD and Fedora's build root have no system MIME table
        ".xhtml": "application/xhtml+xml",
        ".atom": "application/atom+xml",  # unknown to Windows Python
        ".svgxml": "image/svg-xml",  # the older spelling of the svg type
    }

    # A docroot file NAME.ctype gives the type of NAME, changeable between crawls.
    def guess_type(self, path):
        try:
            with open(path + ".ctype", encoding="ascii") as f:
                return f.read().strip()
        except OSError:
            return super().guess_type(path)

    # A docroot file NAME.cdispo gives the Content-Disposition of NAME.
    def send_head(self):
        try:
            cdispo_path = self.translate_path(self.path) + ".cdispo"
            with open(cdispo_path, encoding="ascii") as f:
                self.cdispo = f.read().strip()
        except OSError:
            self.cdispo = None
        return super().send_head()

    def end_headers(self):
        if getattr(self, "cdispo", None):
            self.send_header("Content-Disposition", self.cdispo)
            self.cdispo = None
        super().end_headers()

    # Quieter logging; the launcher captures httrack's own log anyway.
    def log_message(self, fmt, *args):
        if os.environ.get("LOCAL_SERVER_VERBOSE"):
            super().log_message(fmt, *args)

    # --- helpers -----------------------------------------------------------

    def request_cookies(self):
        """Parse the Cookie header into {name: decoded-value}.

        Mirrors PHP's $_COOKIE: values are url-decoded, matching the encoding
        applied when the cookie was set (see set_cookie)."""
        jar = {}
        raw = self.headers.get("Cookie", "")
        for pair in raw.split(";"):
            pair = pair.strip()
            if "=" in pair:
                name, value = pair.split("=", 1)
                jar[name.strip()] = unquote(value.strip())
        return jar

    def set_cookie(self, name, value):
        """Queue a Set-Cookie header, url-encoding the value like PHP's
        setcookie() so spaces/quotes/commas stay a single token that httrack
        can store and replay verbatim."""
        self._set_cookies.append(f"{name}={quote(value)}; Path={COOKIE_PATH}")

    def send_html(self, body, status=200, extra_status=None):
        encoded = PAGE.format(body=body).encode("utf-8")
        self.send_response(status, extra_status)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(encoded)))
        for cookie in self._set_cookies:
            self.send_header("Set-Cookie", cookie)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(encoded)

    def fail_cookie(self, what):
        # The old PHPs answered 500 with the reason in the status line.
        self.send_html("", status=500, extra_status=f"The {what} is missing or invalid")

    # --- dynamic routes ----------------------------------------------------

    def route_entrance(self):
        self.set_cookie("cat", COOKIES["cat"])
        self.set_cookie("cake", COOKIES["cake"])
        self.send_html('\tThis is a <a href="second.php">link</a>')

    def route_second(self):
        jar = self.request_cookies()
        if jar.get("cat") != COOKIES["cat"]:
            return self.fail_cookie("cat")
        if jar.get("cake") != COOKIES["cake"]:
            return self.fail_cookie("cake")
        self.set_cookie("badger", COOKIES["badger"])
        self.send_html('\tThis is a <a href="third.php">link</a>')

    def route_third(self):
        jar = self.request_cookies()
        if jar.get("cat") != COOKIES["cat"]:
            return self.fail_cookie("cat")
        if jar.get("cake") != COOKIES["cake"]:
            return self.fail_cookie("cake")
        if jar.get("badger") != COOKIES["badger"]:
            return self.fail_cookie("badger")
        self.send_html("\tThis is a test.")

    # --cookies-file (#215): the secret page needs a cookie no page ever sets,
    # so it is reachable only when --cookies-file preloads it.
    GATE_COOKIE = ("session", "opensesame")

    def route_gated_index(self):
        self.send_html('\tThis is a <a href="secret.php">link</a>')

    def route_gated_secret(self):
        name, value = self.GATE_COOKIE
        if self.request_cookies().get(name) != value:
            return self.fail_cookie(name)
        self.send_html("\tThis is the secret.")

    # A User-Agent carrying NO_SITEMAP_UA gets a robots.txt with no Sitemap:
    # record, so a test can drive the /sitemap.xml fallback instead.
    NO_SITEMAP_UA = "nositemap"
    # ... and one that additionally Disallows the well-known location, so the
    # fallback has to be refused by the rules this very body carries.
    DENY_SITEMAP_UA = "denysitemap"
    # ... the same Disallow, but with the sitemap also declared: the
    # declaration is the site inviting the fetch and must win.
    DENY_DECLARED_UA = "denydeclared"
    # ... and one that points the sitemap at the site root, to check a subtree
    # crawl is not widened by where the site chooses to put its sitemap.
    SCOPE_SITEMAP_UA = "scopesitemap"
    # ... and one whose Sitemap: line spells its folders with backslashes.
    BACKSLASH_SITEMAP_UA = "bssitemap"
    # ... and one that names held/index.xml, which the test serves from --root.
    HELD_SITEMAP_UA = "heldsitemap"
    # ... and one whose probe fails, with a body past the 1070 bytes that
    # issue #769's over-read needed.
    ERROR_ROBOTS_UA = "errorrobots"
    # ... and one whose robots.txt needs the basicauth login.
    AUTH_ROBOTS_UA = "authrobots"
    # A crawl whose User-Agent holds this gets sitemapdir/pages.xml.gz cut short.
    CUT_SITEMAP_UA = "cutsitemap"
    # ... and "robotsblobNNNN", which sizes the Disallow list so the engine's
    # stored rules come to exactly NNNN bytes, /secret/ last (#1286).
    BLOB_ROBOTS_RE = re.compile(r"robotsblob(\d+)")
    # ... and one whose last Disallow outruns the reader's line buffer, its own
    # tail spelling an Allow that re-opens what the line above forbids (#1294).
    TAIL_ROBOTS_UA = "tailrobots"
    # ... the same Allow written as a line of its own: the control saying the
    # rule is one the engine acts on, so a refusal is the tail going unread.
    TAIL_ONLINE_UA = "tailonline"
    TAIL_RESUME = 1023  # where the old reader resumed: HTS_ROBOTS_LINE_SIZE - 1
    # ... and one whose rule values start on the bytes that separate the
    # engine's character classes: a VT the rule parser skips as whitespace, and
    # a quote it keeps because is_realspace() does not take one.
    CLASS_ROBOTS_UA = "classrobots"
    CLASS_ROBOTS_BODY = b'User-agent: *\nDisallow:\v/vtab/\nDisallow: "/quoted/\n'
    # This one forbids /nobots/ on every host name the server answers.
    NOBOTS_UA = "nobotsrobots"
    # ... and robots.txt answers 503, redirects, or never answers, and
    # "slowlocalrobots" answers 2 seconds late on localhost.
    UNAVAILABLE_ROBOTS_UA = "robots503"
    MOVED_ROBOTS_UA = "robots302"
    HANGING_ROBOTS_UA = "robotshang"
    SLOW_LOCAL_ROBOTS_UA = "slowlocalrobots"
    ROBOTS_HANG_SECONDS = 30

    def tail_robots_body(self, own_line):
        phantom = "Allow: /secret/"
        # /hidden/ is refused by both bodies, so a leg that mirrors it never
        # read this robots.txt at all
        head = "User-agent: *\nDisallow: /hidden/\nDisallow: /secret/\n"
        if own_line:
            return (head + phantom + "\n").encode()
        rule = "Disallow: "
        rule += "a" * (self.TAIL_RESUME - len(rule))
        return (head + rule + phantom + "\n").encode()

    def robots_blob_body(self, blobsize):
        # One "<marker><pattern>\n" line per stored rule, so a rule costs
        # len(pattern) + 2. tests/01_engine-robots.test pins that accounting.
        rules = []
        used = 0
        room = blobsize - (len("/secret/") + 2)
        while used + 12 <= room:
            rules.append("/pad%05d/" % len(rules))
            used += 12
        # A 1- or 2-byte filler cannot be written, and a 1-char one would be the
        # site-wide "/". Give back a pad rule until the remainder is spendable.
        while 0 < room - used < 5 and rules:
            rules.pop()
            used -= 12
        if room - used:
            rules.append("/" + "z" * (room - used - 3))
        rules.append("/secret/")
        return (
            "User-agent: *\n" + "".join("Disallow: %s\n" % r for r in rules)
        ).encode()

    def route_reqheaders(self):
        self.send_raw(str(self.headers).encode(), "text/plain")

    def route_robots(self):
        # The Sitemap: record is group-independent; only --sitemap acts on it.
        ua = self.headers.get("User-Agent") or ""
        hang = os.environ.get("HANG_ROBOTS_LOG")
        if hang:
            # Logged on arrival, because this robots.txt never answers.
            self.append_log(hang, "%s\n" % self.headers.get("Host"))
            time.sleep(3600)
            return
        if self.UNAVAILABLE_ROBOTS_UA in ua:
            self.send_error(503)
            return
        if self.MOVED_ROBOTS_UA in ua:
            self.send_response(302)
            self.send_header("Location", "/moved-robots.txt")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if self.HANGING_ROBOTS_UA in ua:
            time.sleep(self.ROBOTS_HANG_SECONDS)
            return
        host = self.headers.get("Host") or ""
        if self.SLOW_LOCAL_ROBOTS_UA in ua and host.startswith("localhost"):
            time.sleep(2)
        if (
            self.AUTH_ROBOTS_UA in ua
            and self.headers.get("Authorization")
            != "Basic " + base64.b64encode(b"user:secret").decode()
        ):
            self.send_response(401)
            self.send_header("WWW-Authenticate", 'Basic realm="t"')
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if self.ERROR_ROBOTS_UA in ua:
            body = b"# " + b"x" * 4000 + b"\n"
            self.send_response(404, "Not Found")
            self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(body)
            return
        blob = self.BLOB_ROBOTS_RE.search(ua)
        if blob:
            self.send_raw(self.robots_blob_body(int(blob.group(1))), "text/plain")
            return
        if self.CLASS_ROBOTS_UA in ua:
            self.send_raw(self.CLASS_ROBOTS_BODY, "text/plain")
            return
        if self.NOBOTS_UA in ua:
            self.send_raw(b"User-agent: *\nDisallow: /nobots/\n", "text/plain")
            return
        if self.TAIL_ROBOTS_UA in ua or self.TAIL_ONLINE_UA in ua:
            self.send_raw(
                self.tail_robots_body(self.TAIL_ONLINE_UA in ua), "text/plain"
            )
            return
        host = self.headers.get("Host")
        body = "User-agent: *\nDisallow:\n"
        if self.DENY_DECLARED_UA in ua:
            body = (
                "User-agent: *\nDisallow: /sitemap.xml\n"
                f"Sitemap: http://{host}/sitemap.xml\n"
            )
        elif self.DENY_SITEMAP_UA in ua:
            body = "User-agent: *\nDisallow: /sitemap.xml\n"
        elif self.SCOPE_SITEMAP_UA in ua:
            body += f"Sitemap: http://{host}/scopesitemap.xml\n"
        elif self.BACKSLASH_SITEMAP_UA in ua:
            body += f"Sitemap: http://{host}/sitemapdir/x\\..\\index.xml\n"
        elif self.HELD_SITEMAP_UA in ua:
            body += f"Sitemap: http://{host}/held/index.xml\n"
        elif self.NO_SITEMAP_UA not in ua:
            body += f"Sitemap: http://{host}/sitemapdir/index.xml\n"
        body = body.encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/plain")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    # --- sitemap ingestion (issue #712) ------------------------------------
    # orphan*.html are reachable only through the sitemap, served at
    # /sitemapdir/ (named by robots.txt) and /sitemap.xml. Off-host entries must
    # be dropped, and deep1.html proves the seeds keep a full depth budget.

    def route_sitemap_index(self):
        host = self.headers.get("Host")
        self.send_raw(
            '<?xml version="1.0" encoding="UTF-8"?>\n'
            '<sitemapindex xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">'
            f"<sitemap><loc>http://{host}/sitemapdir/pages.xml.gz</loc></sitemap>"
            "<sitemap><loc>http://sitemap-offhost.invalid/s.xml</loc></sitemap>"
            "</sitemapindex>\n".encode(),
            "application/xml",
        )

    def route_sitemap_pages(self):
        host = self.headers.get("Host")
        xml = (
            '<?xml version="1.0" encoding="UTF-8"?>\n'
            '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">'
            f"<url><loc>http://{host}/sitemapdir/orphan1.html</loc></url>"
            "<url><loc>http://sitemap-offhost.invalid/x.html</loc></url>"
            f"<url><loc>http://{host}/sitemapdir/orphan2.html</loc></url>"
            "</urlset>\n"
        ).encode()
        if self.CUT_SITEMAP_UA not in (self.headers.get("User-Agent") or ""):
            self.send_raw(gzip.compress(xml), "application/x-gzip")
            return
        # Announce the whole body, send half of it, then hang up. The padding
        # keeps orphan1.html, listed first, inside the half that arrives.
        pad = "".join(
            "<url><loc>http://sitemap-offhost.invalid/%s</loc></url>"
            % hashlib.sha1(b"%d" % i).hexdigest()
            for i in range(500)
        )
        body = gzip.compress(xml.replace(b"</urlset>", pad.encode() + b"</urlset>"))
        self.send_response(200)
        self.send_header("Content-Type", "application/x-gzip")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body[: len(body) // 2])
        self.close_connection = True

    def route_sitemap_start(self):
        self.send_html("\tNothing links to the sitemap pages.")

    def route_sitemap_orphan1(self):
        self.send_html('\t<a href="deep1.html">deeper</a>')

    def route_sitemap_orphan2(self):
        self.send_html("\tSecond orphan.")

    def route_sitemap_deep1(self):
        self.send_html("\tOne level below an orphan.")

    # chainN lists chain(N+1) and capN.xml, whose one page capN.html must
    # appear only for N below HTS_SITEMAP_MAX_LEVEL.
    def route_sitemap_chain(self):
        host = self.headers.get("Host")
        level = int(self.path.rsplit("/", 1)[-1][len("chain") : -len(".xml")])
        self.send_raw(
            (
                '<?xml version="1.0" encoding="UTF-8"?>\n<sitemapindex>'
                f"<sitemap><loc>http://{host}/sitemapdir/chain{level + 1}.xml"
                "</loc></sitemap>"
                f"<sitemap><loc>http://{host}/sitemapdir/cap{level}.xml"
                "</loc></sitemap></sitemapindex>\n"
            ).encode(),
            "application/xml",
        )

    def route_sitemap_capset(self):
        host = self.headers.get("Host")
        level = self.path.rsplit("/", 1)[-1][len("cap") : -len(".xml")]
        self.send_raw(
            (
                '<?xml version="1.0" encoding="UTF-8"?>\n<urlset>'
                f"<url><loc>http://{host}/sitemapdir/cap{level}.html</loc></url>"
                "</urlset>\n"
            ).encode(),
            "application/xml",
        )

    # A repeat of a queued child is dropped, but a path differing in case is not.
    def route_sitemap_dupindex(self):
        host = self.headers.get("Host")
        self.send_raw(
            (
                '<?xml version="1.0" encoding="UTF-8"?>\n<sitemapindex>'
                + "".join(
                    f"<sitemap><loc>http://{host}/sitemapdir/{n}.xml</loc></sitemap>"
                    for n in ("cap1", "cap1", "CAP1")
                )
                + "</sitemapindex>\n"
            ).encode(),
            "application/xml",
        )

    def route_sitemap_cappage(self):
        self.send_html("\tReached through a nested sitemapindex.")

    def route_sitemap_gatedindex(self):
        host = self.headers.get("Host")
        self.send_raw(
            '<?xml version="1.0" encoding="UTF-8"?><sitemapindex>'
            f"<sitemap><loc>http://{host}/sitemapdir/filtered.xml</loc></sitemap>"
            "</sitemapindex>\n".encode(),
            "application/xml",
        )

    def route_sitemap_filtered(self):
        host = self.headers.get("Host")
        self.send_raw(
            '<?xml version="1.0" encoding="UTF-8"?><urlset>'
            f"<url><loc>http://{host}/sitemapdir/gated.html</loc></url>"
            "</urlset>\n".encode(),
            "application/xml",
        )

    def route_sitemap_gated(self):
        self.send_html("\tListed only by the filtered child sitemap.")

    # A moved sitemap: the marking has to follow the redirect.
    # A root sitemap naming a page below the crawl's start directory and one
    # above it. Only the first may be seeded when the crawl started at /deep/dir/.
    def route_sitemap_scope(self):
        host = self.headers.get("Host")
        self.send_raw(
            '<?xml version="1.0" encoding="UTF-8"?><urlset>'
            f"<url><loc>http://{host}/deep/dir/below.html</loc></url>"
            f"<url><loc>http://{host}/elsewhere/updir.html</loc></url>"
            "</urlset>\n".encode(),
            "application/xml",
        )

    def route_sitemap_deepstart(self):
        self.send_html("\tA start page in a subdirectory, linking nothing.")

    def route_sitemap_below(self):
        self.send_html("\tBelow the start directory.")

    def route_sitemap_updir(self):
        self.send_html("\tAbove the start directory.")

    # A sitemap that fails once: the retry must still be read, but not the
    # sitemap body the error carries.
    sitemap_flaky_seen = 0

    def route_sitemap_flaky(self):
        Handler.sitemap_flaky_seen += 1
        host = self.headers.get("Host")
        body = (
            '<?xml version="1.0" encoding="UTF-8"?><urlset>'
            f"<url><loc>http://{host}/sitemapdir/retried.html</loc></url>"
            "</urlset>\n".encode()
        )
        if Handler.sitemap_flaky_seen > 1:
            self.send_raw(body, "application/xml")
            return
        self.send_response(500)
        self.send_header("Content-Type", "application/xml")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def route_sitemap_retried(self):
        self.send_html("\tListed only by the sitemap that failed once.")

    def route_sitemap_moved(self):
        self.send_response(301)
        self.send_header("Location", "/sitemapdir/pages.xml.gz")
        self.send_header("Content-Length", "0")
        self.end_headers()

    # A sitemap moved onto another host's file, which a page there links.
    def sitemapmove_file(self):
        port = self.server.server_address[1]
        return "http://localhost:%d/sitemapmove/kept.zip" % port

    def route_sitemapmove_offhost(self):
        self.send_response(302)
        self.send_header("Location", self.sitemapmove_file())
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_sitemapmove_start(self):
        self.send_html('\t<a href="link.html">next</a>')

    def route_sitemapmove_link(self):
        self.send_html('\t<a href="%s">kept</a>' % self.sitemapmove_file())

    def route_sitemapmove_kept(self):
        self.send_raw(b"PK kept", "application/zip")

    # The same move, but the file's first fetch drops, so a retry carries it to
    # a page that links it only later.
    sitemapmove_drop_seen = 0

    def route_sitemapmove_retry(self):
        port = self.server.server_address[1]
        self.send_response(302)
        self.send_header(
            "Location", "http://localhost:%d/sitemapmove/dropped.zip" % port
        )
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_sitemapmove_dropped(self):
        Handler.sitemapmove_drop_seen += 1
        if Handler.sitemapmove_drop_seen == 1:
            self.close_connection = True
            return
        self.send_raw(b"PK dropped", "application/zip")

    def route_sitemapmove_start2(self):
        self.send_html('\t<a href="slow.html">next</a>')

    def route_sitemapmove_slow(self):
        time.sleep(2)
        port = self.server.server_address[1]
        self.send_html(
            '\t<a href="http://localhost:%d/sitemapmove/dropped.zip">z</a>' % port
        )

    # A sitemap URL naming a file that a page also links.
    def route_sitemapmove_start3(self):
        self.send_html('\t<a href="direct.zip">d</a>')

    def route_sitemapmove_direct(self):
        self.send_raw(b"PK direct", "application/zip")

    # A sitemap moved to its www twin, whose pages the filters accept.
    def route_sitemapmove_www(self):
        port = self.server.server_address[1]
        self.send_response(302)
        self.send_header("Location", "http://localhost:%d/sitemapmove/real.xml" % port)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_sitemapmove_real(self):
        port = self.server.server_address[1]
        self.send_raw(
            (
                '<?xml version="1.0" encoding="UTF-8"?><urlset>'
                "<url><loc>http://localhost:%d/sitemapmove/frommap.html</loc>"
                "</url></urlset>\n" % port
            ).encode(),
            "application/xml",
        )

    def route_sitemapmove_frommap(self):
        self.send_html('\t<img src="x.png">')

    def route_sitemapmove_png(self):
        self.send_raw(b"\x89PNG map", "image/png")

    # A page slow to answer, so the moved sitemap is fetched while it is awaited.
    def route_sitemapmove_start4(self):
        self.send_html('\t<a href="slowpage.html">next</a>')

    def route_sitemapmove_slowpage(self):
        time.sleep(1)
        self.send_html("\t<p>slow</p>")

    # A sitemap URL naming a directory page without its slash.
    def route_sitemapslash_start(self):
        self.send_html('\t<a href="pg/">p</a>')

    def route_sitemapslash_pg(self):
        self.send_response(302)
        self.send_header("Location", "/sitemapslash/pg/")
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_sitemapslash_dir(self):
        self.send_html("\t<p>dir page</p>")

    # --- JavaScript content types (#302 increment) -------------------------
    # One spelling of the JS type per directory; links inside a script resolve
    # against the parent page, so every target lands directly under /jsmime/.
    JSMIME_TYPES = {
        "xjs": ("application/x-javascript", "js"),
        "txt": ("text/javascript", "js"),
        "app": ("application/javascript", "js"),
        "chs": ("text/javascript; charset=utf-8", "js"),
        "mod": ("text/javascript", "mjs"),
    }

    # Link-free script: scanning it must invent no link and rewrite no byte.
    # q.bin serves the same bytes under a type nothing scans, as the reference.
    JSMIME_QUIET = (
        b'"use strict";\n'
        b'var cfg = { name: "app/main", version: "1.2.3", sep: "/" };\n'
        b'function join(a, b) { return a + "/" + b; }\n'
        b"var re = /^[a-z]+\\.[a-z]+$/;\n"
        b'var tpl = "<div class=\\"x\\">no link here</div>";\n'
        b'var img = "<img srcset=\\"x";\n'
        b"console.log(join(cfg.name, tpl), re, img);\n"
    )
    # The same string in a style sheet; sheet.bin is its reference.
    JSMIME_SHEET = b'a::after { content: "<img srcset=\\"x"; }\n'
    # An untyped page whose URL looks like a script: still a page.
    JSMIME_NODE = b"<html><body><a href=../nod1.html>x</a></body></html>\n"

    @staticmethod
    def jsmime_script(key):
        return (
            b'var a = "%(k)s1.html";\n'
            b"var b = '%(k)s2.html';\n"
            b'window.location = "%(k)s3.html";\n' % {b"k": key.encode()}
        )

    # --- A wrong guess in a script keeps its text ----------------------------
    # Every quoted string of guess.js is a guess that fails or changes type,
    # so its mirrored copy must equal guess.bin.
    JSGUESS_SCRIPT = (
        b'var a = f("./lib/missing.js");\n'
        b'var b = f("./lib/fails.js");\n'
        b'var c = f("./conf/config.json");\n'
        b'var d = f("./lib/spa.js");\n'
        b'import { e } from "./lib/chunk.js";\n'
        b'var g = f("./lib/once.js");\n'
        b'var h = f("./lib/once.js");\n'
        b'var i = f("./lib/jsfail.js");\n'
        b'var j = f("./lib/moved.js");\n'
        b'var k = f("./lib/moved.js");\n'
        b'var l = f("./lib/moved.js");\n'
        b'var m = f("./lib/jsfail5.js");\n'
    )

    jsguess_seen = set()

    def route_jsguess(self):
        rest = urlsplit(self.path).path[len("/jsguess/") :]
        # logged on arrival, so a test can count the requests
        sys.stderr.write("JSGUESS-GET %s\n" % rest)
        sys.stderr.flush()
        again = rest in Handler.jsguess_seen
        Handler.jsguess_seen.add(rest)
        if rest in ("", "index.html"):
            self.send_html(
                '<script src="guess.js"></script>\n'
                '<script src="hit.js"></script>\n'
                '<a href="guess.bin">reference copy</a>\n'
                '<script>var ok = f("/jsguess/lib/ok.js");</script>\n'
                '<script>var da = f("/jsguess/lib/data.json");</script>\n'
                '<script>var xh = f("/jsguess/lib/xhtml.json");</script>\n'
                '<script>var pic = f("/jsguess/lib/pic.jpg");</script>\n'
                '<a href="/jsguess/gone.html">gone</a>\n'
                '<a href="/jsguess/lib/seen.js">seen</a>\n'
                '<script>var se = f("/jsguess/lib/seen.js");</script>\n'
                '<a href="/jsguess/lib/seen.json">seen</a>\n'
                '<script>var sj = f("/jsguess/lib/seen.json");</script>\n'
                '<script type="application/ld+json">{"image": '
                '["/jsguess/lib/ld.png",\n"/jsguess/lib/ldmissing.png"\n]}'
                "</script>\n"
                '<script type="text/x-template">'
                '<img src="/jsguess/lib/tmissing.png"></script>\n'
                '<script>var php = f("/jsguess/lib/app.php");</script>\n'
                '<script>var flt = f("/jsguess/lib/filtered.js");</script>\n'
                '<a href="#" onclick="f(\'/jsguess/lib/click.js\')">c</a>\n'
                '<style>.a{background:url("/jsguess/lib/cssmissing.png")}\n'
                'p{b:image-set("/jsguess/lib/cssset.png",'
                '"/jsguess/lib/cssset2.png")}</style>\n'
            )
        elif rest == "mimef.html":
            self.send_html('<script>var xh = f("/jsguess/lib/xhtml.json");</script>')
        elif rest == "lib/xhtml.json":
            self.send_raw(b"<html/>\n", "application/xhtml+xml")
        elif rest == "hit.js":
            self.send_raw(b'var n = f("./lib/hit2.js");\n', "text/javascript")
        elif rest in ("guess.js", "guess.bin"):
            kind = (
                "text/javascript" if rest == "guess.js" else "application/octet-stream"
            )
            self.send_raw(self.JSGUESS_SCRIPT, kind)
        # once.js and gone.js succeed from their second request on
        elif rest in ("lib/ok.js", "lib/hit2.js") or (
            rest in ("lib/once.js", "lib/gone.js") and again
        ):
            self.send_raw(b"var ok = 1;\n", "text/javascript")
        elif rest == "lib/data.json":
            self.send_raw(b'{"ok": 1}\n', "application/json")
        elif rest == "lib/pic.jpg":
            self.send_raw(b"RIFF\x00\x00\x00\x00WEBPVP8 ", "image/webp")
        elif rest == "lib/fails.js":
            self.send_raw(b"<html>server error</html>\n", "text/html", status=500)
        elif rest == "lib/jsfail.js":
            self.send_raw(b"throw 404;\n", "text/javascript", status=404)
        elif rest == "lib/jsfail5.js":
            self.send_raw(b"throw 500;\n", "text/javascript", status=500)
        elif rest == "lib/moved.js":
            self.send_response(302)
            self.send_header("Location", "/jsguess/lib/gone.js")
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif rest in ("conf/config.json", "lib/spa.js", "lib/seen.json", "lib/app.php"):
            # an app server answering every path with its page
            self.send_raw(b"<html><body>app</body></html>\n", "text/html")
        else:
            self.send_raw(b"<html>not found</html>\n", "text/html", status=404)

    # --- A missed guess leaves its fetch for a later markup link -------------
    def route_jsorphan(self):
        rest = urlsplit(self.path).path[len("/jsorphan/") :]
        sys.stderr.write("JSORPHAN-GET %s\n" % rest)
        sys.stderr.flush()
        if rest in ("", "index.html"):
            self.send_html(
                '<img src="real.png">\n'
                '<script>var a = "alias.png";</script>\n'
                '<script>f("lib/x.js");</script>\n'
                '<script>f("lib/y.js");</script>\n'
                '<script src="lib/y.js"></script>\n'
                '<script>f("lib/r.js");</script>\n'
                '<a href="p2.html">p</a>\n'
            )
        elif rest == "p2.html":
            self.send_html(
                '<script src="lib/x.js"></script>\n<a href="lib/page.html">p</a>\n'
            )
        elif rest == "real.png":
            self.send_raw(b"\x89PNG\r\n\x1a\n", "image/png")
        elif rest in ("alias.png", "lib/r.js"):
            # Apache types a redirect as text/html
            target = "/jsorphan/real.png" if rest == "alias.png" else "page.html"
            self.send_response(302)
            self.send_header("Location", target)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif rest == "lib/page.html":
            self.send_html("page")
        else:
            self.send_raw(b"<html>not found</html>\n", "text/html", status=404)

    # --- A missed guess holds its save name, and its final URL --------------
    def route_jsreuse(self):
        rest = urlsplit(self.path).path[len("/jsreuse/") :]
        sys.stderr.write("JSREUSE-GET %s\n" % rest)
        sys.stderr.flush()
        if rest in ("", "index.html"):
            self.send_html(
                '<script>f("x.js"); f("k.js"); f("s.json");</script>\n'
                '<script>f("a.js");</script>\n<script>f("b.js");</script>\n'
                '<script>f("m.js"); f("/jsreuse//m.js");</script>\n'
                '<script>f("c.png"); f("c.php");</script>\n'
                '<a href="x.html">x</a><a href="k.html">k</a>'
                '<a href="s.html">s</a>\n<a href="p2.html">p2</a>\n'
            )
        elif rest == "p2.html":
            self.send_html(
                '<script src="x.js"></script><img src="k.js">'
                '<a href="s.json">s</a><a href="to-x.html">t</a>\n'
            )
        elif rest in ("x.html", "k.html", "s.html", "s.json", "c.php"):
            self.send_html("real " + rest)
        elif rest in ("a.js", "c.png", "to-x.html"):
            self.send_response(302)
            target = {"a.js": "b.js", "c.png": "c.php"}.get(rest, "x.js")
            self.send_header("Location", "/jsreuse/" + target)
            self.send_header("Content-Length", "0")
            self.end_headers()
        # an update must judge this guess as the first run did
        elif rest == "known/index.html":
            self.send_html('<a href="page.html">p</a><a href="p2.html">q</a>')
        elif rest == "known/p2.html":
            self.send_html('<script>f("lib/old.js")</script>')
        elif rest == "known/page.html":
            self.send_html("page")
        elif rest == "known/lib/old.js":
            self.send_response(302)
            self.send_header("Location", "/jsreuse/known/page.html")
            self.send_header("Content-Length", "0")
            self.end_headers()
        else:
            self.send_raw(b"<html>not found</html>\n", "text/html", status=404)

    # --- .open() takes a name as well as a URL ------------------------------
    # Every unknown path gets a page, as an SPA fallback answers.
    def route_jsopen(self):
        rest = urlsplit(self.path).path[len("/jsopen/") :]
        sys.stderr.write("JSOPEN-GET %s\n" % rest)
        sys.stderr.flush()
        if rest == "app.js":
            body = (
                'caches.open("v1");\n'
                'indexedDB.open("mydb");\n'
                'caches.open("store-x");\n'
                'window.open("docs/guide");\n'
                'window.open("page.html");\n'
                'window.open("http://%s/jsopen/abs/y");\n' % self.headers["Host"]
            )
            self.send_raw(body.encode(), "text/javascript")
            return
        if rest in ("", "index.html"):
            body = PAGE.format(body='<script src="app.js"></script>')
        else:
            body = PAGE.format(body="<p>page %s</p>" % rest)
        self.send_raw(body.encode(), "text/html; charset=utf-8")

    # --- A guess's fetch on an update, and at download time ----------------
    jsmore_seen = set()

    def route_jsmore(self):
        rest = urlsplit(self.path).path[len("/jsmore/") :]
        sys.stderr.write("JSMORE-GET %s\n" % rest)
        sys.stderr.flush()
        again = rest in Handler.jsmore_seen
        Handler.jsmore_seen.add(rest)
        redirects = {
            "always.gif": "m.js",
            "g2.js": "p.html",
            "h.js": "gone.js",
            "rmiss.js": "miss.php",
            "g4.js": "p4.html",
            "q.js": "p4.html",
            "h4.html": "p4.html",
        }
        if rest in ("", "index.html"):
            self.send_html(
                '<script>var a = "m.js"; f("late.js");</script>\n'
                '<a href="two.html">2</a>\n'
            )
        elif rest == "assume.html":
            self.send_html('<script>var a = "m.js";</script><a href="three.html">3</a>')
        elif rest == "two.html":
            self.send_html('<img src="go.gif">')
        elif rest == "three.html":
            self.send_html('<img src="always.gif">')
        elif rest == "go.gif":
            if again:
                self.send_response(302)
                self.send_header("Location", "/jsmore/m.js")
                self.send_header("Content-Length", "0")
                self.end_headers()
            else:
                self.send_raw(b"GIF89a", "image/gif")
        elif redirects.get(rest) is not None:
            self.send_response(302)
            self.send_header("Location", "/jsmore/" + redirects[rest])
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif rest == "late.js" and again:
            self.send_raw(b"var late = 1;\n", "text/javascript")
        elif rest == "known.html":
            self.send_html(
                '<a href="g2.js"></a><a href="p2.html"></a><a href="h.js"></a>'
            )
        elif rest == "p2.html":
            self.send_html('<script>f("g2.js"); f("h.js");</script>')
        elif rest == "p.html":
            self.send_html("page")
        elif rest == "case.html":
            self.send_html(
                '<script>f("x.js");</script><a href="X.html">X</a>'
                '<a href="case2.html">2</a>'
            )
        elif rest == "case2.html":
            self.send_html('<script src="x.js"></script>')
        elif rest == "X.html":
            self.send_html("real X")
        elif rest == "onto.html":
            self.send_html(
                '<script src="onto.js"></script>'
                '<script>f("g4.js"); f("q.js"); f("h4.html");</script>'
                '<a href="onto2.html">2</a>'
            )
        elif rest == "ontolink.html":
            self.send_html(
                '<script>f("g4.js");</script><a href="p4.html">x</a>'
                '<script>f("h4.html");</script>'
            )
        elif rest == "onto.js":
            self.send_raw(b'f("./miss.php"); f("./rmiss.js");\n', "text/javascript")
        elif rest == "onto2.html":
            self.send_html(
                '<a href="miss.php">m</a><a href="p4.html">p</a>'
                '<a href="rmiss.js">r</a>'
            )
        elif rest == "p4.html":
            self.send_html("page 4")
        elif rest == "n1.html":
            self.send_html('<script>f("b.php");</script>')
        elif rest == "bigm.html":
            self.send_html(
                '<script>f("big.json");</script>'
                '<a href="p.html">p</a><a href="bigl.html">l</a>'
            )
        elif rest == "bigl.html":
            self.send_html('<a href="big.json">b</a>')
        elif rest == "big.json":
            self.send_raw(oversize_body(b"JSMORE-BIG"), "text/html")
        else:
            self.send_raw(b"<html>not found</html>\n", "text/html", status=404)

    # 3166: a trailing-slash script guess waits for its reply, keeping its name
    def route_jsslash(self):
        rest = urlsplit(self.path).path[len("/jsslash/") :]
        sys.stderr.write("JSSLASH-GET %s\n" % rest)
        sys.stderr.flush()
        if rest in ("", "index.html"):
            self.send_html(
                '<a href="api/moved.php">moved</a><script>f("api/missing/");'
                ' f("api/html/"); f("api/json/"); f("api/redir-json/");'
                ' f("api/redir-html/");</script>\n'
            )
        elif rest == "api/html/":
            self.send_html("real api page")
        elif rest in ("api/json/", "api/file.json"):
            self.send_raw(b"{}\n", "application/json")
        elif rest == "api/redir-json/":
            self.send_redirect("/jsslash/api/file.json")
        elif rest == "api/redir-html/":
            self.send_redirect("/jsslash/api/redir-html/target")
        elif rest == "api/redir-html/target":
            self.send_html("redirect target")
        # a guess of api/moved.php maps onto the page it moved to
        elif rest == "api/moved.php":
            self.send_redirect("/jsslash/api/moved/")
        elif rest == "api/moved/":
            self.send_html('<a href="/jsslash/late.html">late</a>')
        elif rest == "late.html":
            self.send_html('<script>f("api/moved.php");</script>')
        else:
            self.send_raw(b"<html>not found</html>\n", "text/html", status=404)

    # --- a charset only the header names (3253) -----------------------------
    # name: (status, Content-Type, served body, the saved copy, None if same)
    CHARSETMARK_META = (
        b'<!-- Added by HTTrack --><meta http-equiv="content-type" '
        b'content="text/html;charset=Shift_JIS" /><!-- /Added by HTTrack -->'
    )
    CHARSETMARK_FILES = {
        "missing.html": (
            404,
            "text/html; charset=Shift_JIS",
            b'<!DOCTYPE html>\n<html><script>var q = "\x95\x5c\x5c\x22;x";</script>\n',
            b"<!DOCTYPE html>\n"
            + CHARSETMARK_META
            + b'<html><script>var q = "\x95\x5c\x5c\x22;x";</script>\n',
        ),
        "own.html": (
            404,
            "text/html; charset=Shift_JIS",
            b'<meta charset="Shift_JIS"><p>\x95\x5c</p>\n',
            None,
        ),
        "s.js": (
            200,
            "text/javascript; charset=utf-8",
            b'var s = "\xe4\xb8\xad\\"";\n',
            b'\xef\xbb\xbfvar s = "\xe4\xb8\xad\\"";\n',
        ),
        "s.css": (
            200,
            "text/css; charset=Shift_JIS",
            b'a::after { content: "\x83\x5c"; }\n',
            b'@charset "Shift_JIS";a::after { content: "\x83\x5c"; }\n',
        ),
        "plain.js": (200, "text/javascript; charset=utf-8", b'var s = "a";\n', None),
        # HTTP wins over the file's own declaration
        "other.html": (
            404,
            "text/html; charset=Shift_JIS",
            b'<meta charset="utf-8"><p>\x95\x5c</p>\n',
            CHARSETMARK_META + b'<meta charset="utf-8"><p>\x95\x5c</p>\n',
        ),
        "other.css": (
            200,
            "text/css; charset=Shift_JIS",
            b'@charset "utf-8";a::after { content: "\x83\x5c"; }\n',
            b'@charset "Shift_JIS";'
            b'@charset "utf-8";a::after { content: "\x83\x5c"; }\n',
        ),
        # a script not in UTF-8 is converted, and 0x5C stays a backslash
        "sj.js": (
            200,
            "text/javascript; charset=Shift_JIS",
            b'var q = "\x95\x5c\x5c\x22;x";\n',
            b'\xef\xbb\xbfvar q = "\xe8\xa1\xa8\x5c\x22;x";\n',
        ),
        "l1.js": (
            200,
            "application/javascript; charset=ISO-8859-1",
            b'var e = "\x80\xe9";\n',
            b'\xef\xbb\xbfvar e = "\xe2\x82\xac\xc3\xa9";\n',
        ),
        # an error script with a NUL is saved as served, not cut at the NUL
        "zero.js": (
            404,
            "text/javascript; charset=Shift_JIS",
            b'var q = "\x95\x5c";\0var r = "\x95\x5c";\n',
            None,
        ),
        # a page saved under a name a browser does not open as HTML
        "err.txt": (404, "text/html; charset=Shift_JIS", b"<p>\x95\x5c</p>\n", None),
    }

    def route_charsetmark(self):
        rest = urlsplit(self.path).path[len("/charsetmark/") :]
        if rest in ("", "index.html"):
            body = '<a href="missing.html">x</a> <a href="own.html">x</a>\n'
            body += '<a href="deep.html">x</a> <a href="other.html">x</a>\n'
            body += '<a href="err.txt">x</a> <script src="zero.js"></script>\n'
            for name in self.CHARSETMARK_FILES:
                body += '<a href="%s.bin">x</a> <a href="%s.served">x</a>\n' % (
                    name,
                    name,
                )
            self.send_html(body)
        elif rest == "deep.html":
            self.send_html(
                '<script src="s.js"></script> <script src="plain.js"></script>\n'
                '<script src="sj.js"></script> <script src="l1.js"></script>\n'
                '<link rel="stylesheet" href="s.css" />\n'
                '<link rel="stylesheet" href="other.css" />\n'
            )
        elif rest in self.CHARSETMARK_FILES:
            status, ctype, served, _ = self.CHARSETMARK_FILES[rest]
            self.send_raw(served, ctype, status=status)
        elif rest.endswith(".bin") and rest[:-4] in self.CHARSETMARK_FILES:
            _, _, served, saved = self.CHARSETMARK_FILES[rest[:-4]]
            self.send_raw(saved or served, "application/octet-stream")
        elif rest.endswith(".served") and rest[:-7] in self.CHARSETMARK_FILES:
            _, _, served, _ = self.CHARSETMARK_FILES[rest[:-7]]
            self.send_raw(served, "application/octet-stream")
        else:
            self.send_error(404)

    def route_jsmime(self):
        path = urlsplit(self.path).path
        rest = path[len("/jsmime/") :]
        if rest in ("", "index.html"):
            body = ""
            for key, (_, ext) in self.JSMIME_TYPES.items():
                attr = ' type="module"' if key == "mod" else ""
                body += '\t<script%s src="%s/s.%s"></script>\n' % (attr, key, ext)
            body += '\t<script src="quiet/q.js"></script>\n'
            body += '\t<a href="quiet/q.bin">reference copy</a>\n'
            # sent with no Content-Type
            body += '\t<script src="quiet/notype"></script>\n'
            body += '\t<link rel="stylesheet" href="quiet/sheet" />\n'
            body += '\t<a href="quiet/sheet.bin">reference copy</a>\n'
            body += '\t<a href="page/node.js">page</a>\n'
            # a type the URL would override, then links that prove a scan
            body += '\t<script src="quiet/plain.htm"></script>\n'
            body += '\t<link rel="stylesheet" href="quiet/octet.htm" />\n'
            body += '\t<script src="quiet/linked"></script>\n'
            body += '\t<link rel="stylesheet" href="quiet/linkedsheet" />\n'
            # a declared non-script type stays unscanned
            body += '\t<script src="quiet/data.htm"></script>\n'
            # a declared page or playlist keeps its own parser
            body += '\t<script src="quiet/page.htm"></script>\n'
            body += '\t<script src="quiet/list.htm"></script>\n'
            body += '\t<a href="json/d.json">data</a>\n'
            self.send_html(body)
            return
        if rest == "quiet/q.js":
            self.send_raw(self.JSMIME_QUIET, "text/javascript")
            return
        if rest == "quiet/q.bin":
            self.send_raw(self.JSMIME_QUIET, "application/octet-stream")
            return
        untyped = {
            "quiet/notype": (self.JSMIME_QUIET, None),
            "quiet/sheet": (self.JSMIME_SHEET, None),
            "quiet/sheet.bin": (self.JSMIME_SHEET, "application/octet-stream"),
            "page/node.js": (self.JSMIME_NODE, None),
            "quiet/plain.htm": (self.JSMIME_QUIET, "text/plain"),
            "quiet/octet.htm": (self.JSMIME_SHEET, "application/octet-stream"),
            "quiet/linked": (b'var u = "/jsmime/unt1.html";\n', None),
            "quiet/linkedsheet": (b"a { background: url(../unt2.html); }\n", None),
            "quiet/data.htm": (b'var u = "/jsmime/jsn2.html";\n', "application/json"),
            "quiet/page.htm": (b"<a href=/jsmime/htm1.html>x</a>\n", "text/html"),
            "quiet/list.htm": (b"/jsmime/pls1.html\n", "audio/x-mpegurl"),
        }
        if rest in untyped:
            self.send_raw(*untyped[rest])
            return
        # Loaded by a script or a style sheet, yet each keeps its own type.
        if rest == "keep/index.html":
            self.send_html(
                '<script src="gone"></script><link rel="stylesheet" href="fail" />'
                '<script src="pic"></script><script src="nul"></script>\n'
            )
            return
        if rest in ("keep/gone", "keep/fail"):
            body = b"no such file\n"
            self.send_response(404 if rest == "keep/gone" else 500)
            if rest == "keep/gone":
                self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(body)
            return
        if rest == "keep/nul":
            # untyped, and binary by its NULs
            self.send_raw(b"var a = 1;\n" + b"\0" * 64, None)
            return
        if rest == "keep/pic":
            cdispo = [("Content-Disposition", 'attachment; filename="pic.jpg"')]
            self.send_raw(self.JSMIME_QUIET, "text/html", cdispo)
            return
        if rest == "json/d.json":
            # Not a script type: widening the JS set must not reach this one.
            self.send_raw(b'{ "u": "jsn1.html" }\n', "application/json")
            return
        key = rest.split("/")[0]
        if key in self.JSMIME_TYPES:
            ctype, ext = self.JSMIME_TYPES[key]
            if rest == "%s/s.%s" % (key, ext):
                self.send_raw(self.jsmime_script(key), ctype)
                return
        elif re.fullmatch(r"[a-z]{3}[123]\.html", rest):
            self.send_html("\tTarget %s reached from a script.\n" % rest)
            return
        self.send_error(404)

    # Feeds (#2229): each carries the same attribute links, and only the one
    # served as a feed type may have them followed.
    FEEDMIME_TYPES = {
        "rss": "application/rss+xml",
        "atom": "application/atom+xml",
        "txt": "text/xml",
        "app": "application/xml",
    }

    def feedmime_body(self, key):
        if key == "atom":
            return (
                '<?xml version="1.0"?>\n'
                '<feed xmlns="http://www.w3.org/2005/Atom"><title>atom</title>\n'
                '<link rel="self" href="atom-href.html"/>\n'
                '<entry><link rel="enclosure" href="atom-enc.mp3"/></entry>\n'
                "</feed>\n"
            ).encode()
        return (
            '<?xml version="1.0"?>\n'
            '<rss version="2.0" xmlns:atom="http://www.w3.org/2005/Atom">\n'
            "<channel><title>%s</title><link>%s-text.html</link>\n"
            '<atom:link rel="self" href="%s-href.html"/>\n'
            "<item><title>i</title>"
            '<enclosure url="%s-enc.mp3" type="audio/mpeg" length="4"/>'
            "</item>\n</channel></rss>\n" % (key, key, key, key)
        ).encode()

    def route_feedmime(self):
        rest = urlsplit(self.path).path[len("/feedmime/") :]
        if rest in ("", "index.html"):
            self.send_html(
                "".join(
                    '\t<a href="%s.feed">%s</a>\n' % (k, k) for k in self.FEEDMIME_TYPES
                )
            )
        elif rest.endswith(".feed") and rest[:-5] in self.FEEDMIME_TYPES:
            key = rest[:-5]
            self.send_raw(self.feedmime_body(key), self.FEEDMIME_TYPES[key])
        elif re.fullmatch(r"[a-z]+-(text|href)\.html", rest):
            self.send_html("\tTarget %s reached from a feed.\n" % rest)
        elif re.fullmatch(r"[a-z]+-enc\.mp3", rest):
            self.send_raw(b"ID3\0", "audio/mpeg")
        else:
            self.send_error(404)

    # xml:base is a base, not a link: a feed with an absolute one, and an HTML
    # page, which ignores it, with a relative one. Unquoted, empty and
    # fragment values too, and an empty link.
    def route_xmlbase(self):
        rest = urlsplit(self.path).path[len("/xmlbase/") :]
        base = "http://127.0.0.1:%d/xmlbase/blog/" % self.server.server_address[1]
        if rest in ("", "index.html"):
            self.send_html('\t<a href="feed.feed">f</a> <a href="page.html">p</a>\n')
        elif rest == "feed.feed":
            body = (
                '<?xml version="1.0"?>\n'
                '<feed xmlns="http://www.w3.org/2005/Atom" xml:base="%s">\n'
                '<link rel="alternate" href="p2.html"/>\n'
                '<entry xml:base=%s><link href="p2.html"/></entry>\n'
                '<entry xml:base="%s#f" id="q"/></feed>\n' % (base, base, base)
            )
            self.send_raw(body.encode(), "application/rss+xml")
        elif rest == "page.html":
            self.send_raw(
                b'<html xmlns="http://www.w3.org/1999/xhtml" xml:base="blog/">'
                b'<body><a href="p3.html">p</a><a href="">a</a><p xml:base="">e</p>'
                b'<base href=""><applet codebase=""></applet><p xml:base=blog/>u</p>'
                b'<base href=blog/>b<p xml:base="blog/#f">f</p><base href="x/#f">g'
                b'<base href=x/#f>h<applet codebase="x/#f" code="A.class">i</applet>'
                b"<p xml:base=zq7/#x>a src=leak2.gif</p>"
                b"<base href=a/#x>z src=y.gif </p>"
                b"</body></html>\n",
                "text/html",
            )
        elif rest.endswith("A.class"):
            self.send_raw(b"\xca\xfe\xba\xbe", "application/java-vm")
        elif re.fullmatch(r"(blog/)?(p2\.html|p3\.html|index\.html)?", rest):
            self.send_html("\tTarget %s reached.\n" % rest)
        else:
            self.send_error(404)

    # --- type/extension matrix (issue #267 family) -------------------------

    def send_raw(self, body, content_type, extra_headers=(), status=200):
        """Send a raw body with an explicit Content-Type, or none at all when
        content_type is None (to observe httrack's typeless-file naming)."""
        self.send_response(status)
        if content_type is not None:
            self.send_header("Content-Type", content_type)
        for name, value in extra_headers:
            self.send_header(name, value)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    # 20 images whose replies offer keep-alive, so most go out on a reused
    # socket (2371, 2377). /kalist/ offers it in a list, as Apache does (2455).
    def route_keepalive(self, path):
        conn = "Upgrade, Keep-Alive" if path.startswith("/kalist/") else "keep-alive"
        ka = (("Connection", conn),)
        self.close_connection = False  # keep the socket open, as offered
        if path.endswith(".png"):
            self.send_raw(self.FAKE_PNG, "image/png", ka)
            return
        imgs = "".join('<img src="i%d.png">\n' % i for i in range(1, 21))
        self.send_raw(f"<html><body>\n{imgs}</body></html>\n".encode(), "text/html", ka)

    # Pages a site serves confined (3251). A conditional request gets a 304
    # that is bare unless armed, so an update takes the rest from its cache.
    CONFINE = {
        "sandboxed.html": (("Content-Security-Policy", "sandbox"),),
        "policies.html": (
            (
                "Content-Security-Policy",
                "default-src 'none'; upgrade-insecure-requests",
            ),
            ("Content-Security-Policy", "block-all-mixed-content"),
            ("Content-Security-Policy", "script-src 'none'"),
        ),
        "long.html": (("Content-Security-Policy", "default-src 'self' " + "a" * 3000),),
        "huge.html": (("Content-Security-Policy", "default-src 'self' " + "a" * 7900),),
        "lower.html": (("content-security-policy", "sandbox"),),
        "folded.html": (
            ("Content-Security-Policy", "default-src 'none';\r\n script-src 'none'"),
        ),
        "vtab.html": (("Content-Security-Policy", "default-src 'none'\vscript-src *"),),
        "nosniff.txt": (("X-Content-Type-Options", "nosniff"),),
        "download.html": (("Content-Disposition", 'attachment; filename="d.html"'),),
        "longcd.html": (
            ("Content-Disposition", 'attachment; filename="%s.html"' % ("d" * 3500)),
        ),
        "tabfold.html": (("Content-Security-Policy", "script-src *;\r\n\tsandbox"),),
        "plain.html": (),
        "later.html": (),
        "mixed.html": (
            ("Content-Security-Policy", "sandbox"),
            ("X-Content-Type-Options", "nosniff"),
        ),
    }
    # After /confine/arm, these pages send new policies, on a 304 too. An empty
    # one replaces nothing.
    CONFINE_ARMED = {
        "sandboxed.html": (("Content-Security-Policy", ""),),
        "later.html": (("Content-Security-Policy", "sandbox"),),
        "mixed.html": (("Content-Security-Policy", "script-src 'none'"),),
    }
    confine_armed = False

    def route_confine(self, path):
        name = path[len("/confine/") :]
        armed = Handler.confine_armed and self.CONFINE_ARMED.get(name)
        if name == "index.html":
            links = "".join('<a href="%s">%s</a>\n' % (n, n) for n in self.CONFINE)
            self.send_html("<html><body>\n%s</body></html>\n" % links)
        elif name == "arm":
            Handler.confine_armed = True
            self.send_html("armed\n")
        elif name not in self.CONFINE:
            self.send_error(404)
        elif self.headers.get("If-Modified-Since") or self.headers.get("If-None-Match"):
            self.send_response(304)
            self.send_header("ETag", '"%s"' % name)
            for header in armed or ():
                self.send_header(*header)
            self.end_headers()
        else:
            ctype = "text/plain" if name.endswith(".txt") else "text/html"
            extra = (("ETag", '"%s"' % name),) + (armed or self.CONFINE[name])
            self.send_raw(b"<script>CONFINED</script>\n", ctype, extra)

    # Fake-binary blobs for the image/pdf/typeless cases.
    FAKE_PNG = b"\x89PNG\r\n\x1a\n" + b"\x00" * 64
    FAKE_PDF = b"%PDF-1.4\n" + b"\x00" * 64
    FAKE_JPEG = b"\xff\xd8\xff\xe0" + b"\x00" * 64
    BIG_JPEG = b"\xff\xd8\xff\xe0" + bytes(range(256)) * 64  # > sniff window

    # path -> (body, content_type); None sends no header, "" sends an empty
    # Content-Type value (no usable type, must be treated like None).
    TYPE_MATRIX = {
        "/types/control.php": (b"<html><body>control</body></html>", "text/html"),
        "/types/photo.png": (FAKE_PNG, "image/png"),
        "/types/doc.pdf": (FAKE_PDF, "application/pdf"),
        "/types/notype.png": (FAKE_PNG, None),
        "/types/notype.pdf": (FAKE_PDF, None),
        "/types/emptyct.png": (FAKE_PNG, ""),
        "/types/lie.png": (FAKE_PNG, "text/html"),
        "/types/wrongtype.jpg": (FAKE_JPEG, "image/png"),
        "/types/bigtype.jpg": (BIG_JPEG, "image/png"),
        "/types/report.pdf": (b"<html><body>real page</body></html>", "text/html"),
        "/types/page.htm": (b"<html><body>htm page</body></html>", "text/html"),
        "/types/script.js": (b"var x = 1;\n", "application/javascript"),
        "/types/style.css": (b"body { color: red; }\n", "text/css"),
        "/types/data.json": (b'{"k": "v"}\n', "application/json"),
        "/types/gen.php": (FAKE_PNG, "image/png"),
    }

    def route_types_index(self):
        body = (
            '\t<a href="control.php">control</a>\n'
            '\t<img src="photo.png" />\n'
            '\t<a href="doc.pdf">doc</a>\n'
            '\t<img src="notype.png" />\n'
            '\t<a href="notype.pdf">notypepdf</a>\n'
            '\t<img src="emptyct.png" />\n'
            '\t<img src="lie.png" />\n'
            '\t<img src="wrongtype.jpg" />\n'
            '\t<img src="bigtype.jpg" />\n'
            '\t<img src="mutant.jpg" />\n'
            '\t<img src="packed.jpg" />\n'
            '\t<a href="report.pdf">report</a>\n'
            '\t<a href="page.htm">htm</a>\n'
            '\t<script src="script.js"></script>\n'
            '\t<link rel="stylesheet" href="style.css" />\n'
            '\t<a href="data.json">json</a>\n'
            '\t<img src="gen.php?id=5" />\n'
        )
        self.send_html(body)

    def route_types(self):
        path = urlsplit(self.path).path
        body, ctype = self.TYPE_MATRIX[path]
        self.send_raw(body, ctype)

    # content changes between crawls: run 1 sniffs JPEG, the update pass must
    # keep the run-1 name (recorded verdict) even though the body is now PNG
    MUTANT_SEEN = set()

    def route_types_mutant(self):
        path = urlsplit(self.path).path
        body = self.FAKE_PNG if path in self.MUTANT_SEEN else self.FAKE_JPEG
        if self.command != "HEAD":
            self.MUTANT_SEEN.add(path)
        self.send_raw(body, "image/png")

    # gzip on the wire: the sniff must see the decoded body, not the stream
    def route_types_packed(self):
        self.send_raw(
            gzip.compress(self.FAKE_JPEG),
            "image/png",
            extra_headers=[("Content-Encoding", "gzip")],
        )

    # A gzip-coded HTML page whose decoded body is known, for the verbatim-WARC
    # differential (stored compressed bytes must inflate to this).
    WARCGZ_BODY = b"<html><body>verbatim gzip page for WARC strategy A</body></html>\n"

    # This non-HTML gzip body takes the direct-to-disk path, unlike the page.
    WARCGZ_BIN_BODY = b"verbatim gzip octet-stream body for the WARC is_write path\n"

    def route_warcgz_index(self):
        self.send_html(
            '\t<a href="page.html">page</a>\n' '\t<a href="data.bin">data</a>\n'
        )

    def route_warcgz_page(self):
        self.send_raw(
            gzip.compress(self.WARCGZ_BODY),
            "text/html",
            extra_headers=[("Content-Encoding", "gzip")],
        )

    def route_warcgz_data(self):
        self.send_raw(
            gzip.compress(self.WARCGZ_BIN_BODY),
            "application/octet-stream",
            extra_headers=[("Content-Encoding", "gzip")],
        )

    # 200 KB of zeros in a few hundred gzip bytes: over a -m between the two.
    def route_warcgz_big(self):
        self.send_raw(
            gzip.compress(b"\0" * 200000),
            "application/octet-stream",
            extra_headers=[("Content-Encoding", "gzip")],
        )

    # The same as a page, which is decoded in memory rather than on disk.
    def route_warcgz_big_html(self):
        self.send_raw(
            gzip.compress(b"<html>" + b" " * 200000 + b"</html>"),
            "text/html",
            extra_headers=[("Content-Encoding", "gzip")],
        )

    # A .gz saved packed: its coded size is its size on disk.
    def route_warcgz_packed(self):
        self.send_raw(
            gzip.compress(b"\0" * 200000),
            "application/x-gzip",
            extra_headers=[("Content-Encoding", "gzip")],
        )

    # Announces a gzip body and sends none.
    def route_warcgz_empty(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Encoding", "gzip")
        self.send_header("Content-Length", "50000")
        self.send_header("Connection", "close")
        self.end_headers()
        self.close_connection = True

    def route_warcgz_missing(self):
        self.send_raw(
            gzip.compress(b"<html>gone</html>"),
            "text/html",
            extra_headers=[("Content-Encoding", "gzip")],
            status=404,
        )

    # 257 MiB of zeros in ~260 KB gzip: past the old 256 MiB cap, under the
    # ratio guard.
    _warcgz_huge = None

    @classmethod
    def warcgz_huge_body(cls):
        if cls._warcgz_huge is None:
            # a full flush resets the window, so the one block repeats verbatim
            chunk = b"\0" * (1 << 20)
            z = zlib.compressobj(9, zlib.DEFLATED, -15)
            block = z.compress(chunk) + z.flush(zlib.Z_FULL_FLUSH)
            crc = 0
            for _ in range(257):
                crc = zlib.crc32(chunk, crc)
            cls._warcgz_huge = (
                b"\x1f\x8b\x08\0\0\0\0\0\0\xff"
                + block * 257
                + zlib.compressobj(9, zlib.DEFLATED, -15).flush()
                + struct.pack("<II", crc, (257 << 20) & 0xFFFFFFFF)
            )
        return cls._warcgz_huge

    def route_warcgz_huge_bin(self):
        self.send_raw(
            self.warcgz_huge_body(),
            "application/octet-stream",
            extra_headers=[("Content-Encoding", "gzip")],
        )

    def route_warcgz_huge_html(self):
        self.send_raw(
            self.warcgz_huge_body(),
            "text/html",
            extra_headers=[("Content-Encoding", "gzip")],
        )

    # --- content codings ---------------------------------------------------
    # Canned br/zstd bodies (no brotli/zstd module in the stdlib): both decode
    # to CODEC_BODY. Regenerate with the brotli/zstd CLIs over that string.
    CODEC_BODY = (
        b"<html><head><title>codec</title></head>"
        b"<body><p>coded body</p></body></html>"
    )
    CODEC_BR = base64.b64decode(
        "G0sAAAQccqSBBfJlUvOccsDeitqC9CbHwENWiptQj5aExP0mBjjVgy2DF17olLzLo2T2Eg=="
    )
    CODEC_ZSTD = base64.b64decode(
        "KLUv/SBMFQIAFAM8aHRtbD48aGVhZD48dGl0bGU+Y29kZWM8LzwvYm9keT48"
        "cGQgPC9wPjwvL2h0bWw+BQA7p8QMDNQ1PgcWhjkG"
    )

    def route_codec_index(self):
        self.send_html(
            '\t<a href="br.html">br</a>\n'
            '\t<a href="zstd.html">zstd</a>\n'
            '\t<a href="junk.html">junk</a>\n'
            '\t<a href="bad.html">bad</a>\n'
            '\t<a href="bin.dat">bin</a>\n'
            '\t<a href="ae.html">ae</a>\n'
        )

    def route_codec_br(self):
        self.send_raw(
            self.CODEC_BR, "text/html", extra_headers=[("Content-Encoding", "br")]
        )

    def route_codec_zstd(self):
        self.send_raw(
            self.CODEC_ZSTD, "text/html", extra_headers=[("Content-Encoding", "zstd")]
        )

    # Junk token on a plain body: the page must survive (broken servers do this)
    def route_codec_junk(self):
        self.send_raw(
            b"<html><body><p>junk coding</p></body></html>",
            "text/html",
            extra_headers=[("Content-Encoding", "utf-8")],
        )

    # A real coding we have no decoder for: the fetch must fail rather than
    # save the coded bytes as the page.
    def route_codec_bad(self):
        self.send_raw(
            b"<html><body><p>never decoded</p></body></html>",
            "text/html",
            extra_headers=[("Content-Encoding", "compress")],
        )

    # Same, on a non-HTML body: this takes the direct-to-disk (is_write) branch,
    # a different discard path than the in-memory bad.html above.
    def route_codec_bin(self):
        self.send_raw(
            b"\x00\x01\x02 CODED-BINARY-MUST-NOT-LAND \xff\xfe" * 8,
            "application/octet-stream",
            extra_headers=[("Content-Encoding", "compress")],
        )

    # Windows python appends by seek then write, so parallel appends lose lines.
    LOG_LOCK = threading.Lock()

    def append_log(self, path, text):
        with Handler.LOG_LOCK, open(path, "a", newline="\n") as fp:
            fp.write(text)

    # --- coded re-fetch that fails to decode (#557) -------------------------
    # Pass 2 (--update) serves a body that cannot be decoded, and the mirrored
    # copy must survive. fresh.html is the control, whose pass-2 body decodes.
    REFETCH_SEEN = {}

    def refetch_pass(self):
        """1 on the first body fetch of this path, N on the Nth. HEADs don't
        count, so a stray one can't shift which pass gets the special body."""
        if self.command == "HEAD":
            return 1
        seen = Handler.REFETCH_SEEN.get(self.path, 0) + 1
        Handler.REFETCH_SEEN[self.path] = seen
        return seen

    @staticmethod
    def gzipped(body):
        return gzip.compress(body)

    @staticmethod
    def bad_gzip(body):
        """A gzip stream whose deflate payload is mangled: inflate fails partway
        through, after some plausible output has already been produced."""
        raw = bytearray(gzip.compress(body))
        raw[20:40] = b"\xff" * 20
        return bytes(raw[:-4])

    def send_coded(self, body, content_type, coding="gzip"):
        self.send_raw(body, content_type, extra_headers=[("Content-Encoding", coding)])

    def route_upcodec_index(self):
        self.send_html(
            '\t<a href="mem.html">mem</a>\n'
            '\t<a href="disk.bin">disk</a>\n'
            '\t<a href="unsup.html">unsup</a>\n'
            '\t<a href="fresh.html">fresh</a>\n'
            '\t<a href="freshdisk.bin">freshdisk</a>\n'
        )

    MEM_V1 = b"<html><body><p>MIRRORED-MEM-V1</p></body></html>"
    DISK_V1 = b"MIRRORED-DISK-V1\n" + b"\x00\x01\x02\xff" * 8192
    UNSUP_V1 = b"<html><body><p>MIRRORED-UNSUP-V1</p></body></html>"

    def route_upcodec_mem(self):
        if self.refetch_pass() == 1:
            self.send_coded(self.gzipped(self.MEM_V1), "text/html")
        else:
            self.send_coded(self.bad_gzip(self.MEM_V1), "text/html")

    def route_upcodec_disk(self):
        if self.refetch_pass() == 1:
            self.send_coded(self.gzipped(self.DISK_V1), "application/octet-stream")
        else:
            self.send_coded(self.bad_gzip(self.DISK_V1), "application/octet-stream")

    # Pass 2 switches to a coding we have no decoder for.
    def route_upcodec_unsup(self):
        if self.refetch_pass() == 1:
            self.send_coded(self.gzipped(self.UNSUP_V1), "text/html")
        else:
            self.send_coded(self.UNSUP_V1, "text/html", coding="compress")

    def route_upcodec_fresh(self):
        pass1 = self.refetch_pass() == 1
        body = b"<html><body><p>FRESH-V%d</p></body></html>" % (1 if pass1 else 2)
        self.send_coded(self.gzipped(body), "text/html")

    # Same, direct-to-disk: the update pass decodes, so the temp is renamed over
    # an existing mirror file.
    def route_upcodec_freshdisk(self):
        pass1 = self.refetch_pass() == 1
        body = b"FRESHDISK-V%d\n" % (1 if pass1 else 2) + b"\x03\x02\x01\xfe" * 8192
        self.send_coded(self.gzipped(body), "application/octet-stream")

    # #562: pass 1 mirrors fully; pass 2 (--update) declares the full
    # Content-Length but delivers half then closes, so httrack refuses the partial.
    PAGE_V1 = b"<html><body><p>MIRRORED-PAGE-V1</p></body></html>"
    BIN_V1 = b"MIRRORED-BIN-V1\n" + b"\x00\x01\x02\xff" * 8192

    def route_uptrunc_index(self):
        self.send_html(
            '\t<a href="page.html">page</a>\n'
            '\t<a href="file.bin">file</a>\n'
            '\t<a href="stay.html">stay</a>\n'
        )

    def send_truncated(self, body, content_type, extra_headers=()):
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        for name, value in extra_headers:
            self.send_header(name, value)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command == "HEAD":
            return
        try:
            self.wfile.write(body[: len(body) // 2])  # short, then close
            self.wfile.flush()
        except OSError:
            pass

    def route_uptrunc_page(self):
        if self.refetch_pass() == 1:
            self.send_raw(self.PAGE_V1, "text/html")
        else:
            self.send_truncated(self.PAGE_V1, "text/html")

    def route_uptrunc_file(self):
        if self.refetch_pass() == 1:
            self.send_raw(self.BIN_V1, "application/octet-stream")
        else:
            self.send_truncated(self.BIN_V1, "application/octet-stream")

    # Control: fully served both passes, so a normal --update still lands.
    def route_uptrunc_stay(self):
        v = 1 if self.refetch_pass() == 1 else 2
        self.send_raw(b"<html><body><p>STAY-V%d</p></body></html>" % v, "text/html")

    # Same, with nothing hypertext coming in short: a page that gave up before
    # parsing holds the whole purge (#1390), which hides what #562 fixed.
    def route_uptruncbin_index(self):
        gone = '\t<a href="gone.html">gone</a>\n' if self.refetch_pass() == 1 else ""
        self.send_html(
            '\t<a href="file.bin">file</a>\n' '\t<a href="stay.html">stay</a>\n' + gone
        )

    # gzip-coded, so the fetch lands in a temporary and nothing notes the
    # mirrored copy before the body comes in short.
    def route_uptruncbin_file(self):
        body = self.gzipped(self.BIN_V1)
        if self.refetch_pass() == 1:
            self.send_coded(body, "application/octet-stream")
        else:
            self.send_truncated(
                body,
                "application/octet-stream",
                extra_headers=[("Content-Encoding", "gzip")],
            )

    def route_uptruncbin_stay(self):
        v = 1 if self.refetch_pass() == 1 else 2
        self.send_raw(b"<html><body><p>BINSTAY-V%d</p></body></html>" % v, "text/html")

    # It is linked on pass 1 only, so its removal proves the purge ran.
    def route_uptruncbin_gone(self):
        self.send_raw(b"<html><body><p>GONE-V1</p></body></html>", "text/html")

    # --- re-fetch cut mid-header, so nothing is stored (#746, #748) ---------
    KEEP_PAGE = b"<html><body><p>KEEP-PAGE-V1</p></body></html>"
    KEEP_BIN = b"KEEP-BIN-V1\n" + b"\x51\x52\x53\x54" * 512
    KEEP_ERR = b"KEEP-ERR-V1\n" + b"\x61\x62\x63\x64" * 512

    def send_cut_headers(self):
        """Hang up mid-header: the response never becomes parseable."""
        self.close_connection = True
        try:
            self.wfile.write(b"HTTP/1.0 200 OK\r\nContent-Ty")
            self.wfile.flush()
        except OSError:
            pass
        self.connection.close()

    def route_keep_index(self):
        self.refetch_pass()
        self.send_html(
            '\t<a href="page.html">page</a>\n'
            '\t<a href="data.bin">data</a>\n'
            '\t<a href="err.bin">err</a>\n'
            '\t<a href="stay.bin">stay</a>\n'
        )

    def route_keep_page(self):
        if self.refetch_pass() == 1:
            self.send_raw(self.KEEP_PAGE, "text/html")
        else:
            self.send_cut_headers()

    def route_keep_data(self):
        if self.refetch_pass() == 1:
            self.send_raw(self.KEEP_BIN, "application/octet-stream")
        else:
            self.send_cut_headers()

    # Control: an HTTP error on the same resource already keeps the copy, so
    # the cut-header routes above must end up indistinguishable from it.
    def route_keep_err(self):
        if self.refetch_pass() == 1:
            self.send_raw(self.KEEP_ERR, "application/octet-stream")
        else:
            self.send_response(500)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", "0")
            self.end_headers()

    # Control: answers normally, with a new body on pass 2, so a fix that
    # stopped overwriting mirrored files altogether would be caught.
    def route_keep_stay(self):
        v = 1 if self.refetch_pass() == 1 else 2
        self.send_raw(
            b"KEEP-STAY-V%d\n" % v + b"\x71\x72\x73\x74" * 512,
            "application/octet-stream",
        )

    # Range-capable asset for 343: a resume at or past the end gets the 416 the
    # on-disk acceptance path reads as "already complete", shorter gets a 206.
    RANGED_BIN = b"RANGED-" + bytes((i * 11 + 5) % 256 for i in range(8192))

    # Same body under a known extension (#1926): the delayed placeholder used to
    # drop that extension, so the previous mirror's copy could not be found.
    RANGED_GIF = b"GIF89a" + bytes((i * 7 + 3) % 256 for i in range(8192))

    def send_ranged(self, body, content_type):
        log = os.environ.get("RANGED_LOG")
        if log:
            self.append_log(
                log,
                "%s\t%s\n"
                % (
                    self.headers.get("Range", "-"),
                    self.headers.get("Accept-Encoding", "-"),
                ),
            )
        m = re.match(r"bytes=(\d+)-", self.headers.get("Range", "") or "")
        start = int(m.group(1)) if m else 0
        if not m or start == 0:
            self.send_raw(body, content_type)
        elif start >= len(body):
            self.send_response(416, "Requested Range Not Satisfiable")
            # A real server labels its 416 error page text/html.
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Range", "bytes */%d" % len(body))
            self.send_header("Content-Length", "0")
            self.end_headers()
        else:
            self.send_response(206, "Partial Content")
            self.send_header("Content-Type", content_type)
            self.send_header(
                "Content-Range", "bytes %d-%d/%d" % (start, len(body) - 1, len(body))
            )
            self.send_header("Content-Length", str(len(body) - start))
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(body[start:])

    def route_ranged_asset(self):
        self.send_ranged(self.RANGED_BIN, "application/octet-stream")

    def route_ranged_gif(self):
        self.send_ranged(self.RANGED_GIF, "image/gif")

    # 3272: a file always cut short, under a name another link's file held on
    # the last run.
    def route_diskcopy_cut(self):
        self.send_truncated(self.RANGED_BIN, "application/octet-stream")

    # The same under a name whose type only the reply gives.
    def route_diskcopy_cutzip(self):
        self.send_truncated(self.RANGED_BIN, "application/zip")

    def route_diskcopy_otherzip(self):
        self.send_raw(b"MALLORY\n", "application/zip")

    # Cut short when asked whole, ranged after, so a partial left by a cut
    # server resumes on the next run.
    def route_diskcopy_cutonce(self):
        if re.match(r"bytes=[1-9]", self.headers.get("Range", "") or ""):
            self.send_ranged(self.RANGED_BIN, "application/octet-stream")
        else:
            self.send_truncated(self.RANGED_BIN, "application/octet-stream")

    # The second half of the file, as a 206 nobody asked for.
    def route_diskcopy_u206(self):
        body = self.RANGED_BIN
        start = len(body) // 2
        self.send_response(206, "Partial Content")
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header(
            "Content-Range", "bytes %d-%d/%d" % (start, len(body) - 1, len(body))
        )
        self.send_header("Content-Length", str(len(body) - start))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body[start:])

    # 3275: a redirect to a file that does not fit its name, so the moved page
    # takes that name.
    def route_diskcopy_moved(self):
        self.send_redirect("/ranged/asset.gif")

    # 3275: files under one name. b drops every connection before a reply, h
    # is a page, n304 answers 304 once while the root holds n304-once, lm
    # sends a date and answers 304 to any If-Modified-Since.
    def route_diskcopy_splice(self):
        part = self.path.split("/")[2]
        once = os.path.join(self.directory, "n304-once")
        if (part == "n304" and os.path.exists(once)) or (
            part == "lm" and self.headers.get("If-Modified-Since")
        ):
            if part == "n304":
                os.unlink(once)
            self.send_response(304)
            self.end_headers()
        elif part == "lm":
            self.send_raw(
                b"A" * 100,
                "application/octet-stream",
                (("Last-Modified", "Mon, 01 Jan 2024 00:00:00 GMT"),),
            )
        elif part in ("a", "n304"):
            self.send_raw(b"A" * 100, "application/octet-stream")
        elif part == "h":
            self.send_raw(b"A" * 100, "text/html")
        elif part == "b":
            self.close_connection = True
            self.connection.close()
        else:
            self.send_ranged(self.RANGED_BIN, "application/octet-stream")

    # A gzip-coded body too large for the crawl's -M, sent slowly so the cap
    # stops it midway.
    def route_diskcopy_gzip(self):
        body = gzip.compress(os.urandom(1 << 20))  # random, so it stays large
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Encoding", "gzip")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        try:
            for i in range(0, len(body), 65536):
                self.wfile.write(body[i : i + 65536])
                self.wfile.flush()
                time.sleep(0.05)
        except OSError:
            pass

    # A type no extension maps to, so the mirror names this one from the URL
    # alone and the saved name carries no extension at all (#1926).
    def route_ranged_bare(self):
        self.send_ranged(self.RANGED_GIF, "application/x-httrack-nomap")

    # 2647: a UTF-16 stylesheet is saved as UTF-8, half its size, so a resume
    # from the saved size gets a 206 of raw UTF-16; the UTF-8 copy gets a 416.
    U16_CSS = "".join("/* line %03d */ body { color: red; }\n" % i for i in range(200))

    def u16_log(self, status):
        log = os.environ.get("U16_LOG")
        if log:
            rng = self.headers.get("Range", "-")
            self.append_log(log, "%s\t%s\t%d\n" % (self.path, rng, status))

    def u16_ranged(self, body):
        m = re.match(r"bytes=(\d+)-", self.headers.get("Range", "") or "")
        start = int(m.group(1)) if m else 0
        self.u16_log(200 if start == 0 else 416 if start >= len(body) else 206)
        self.send_ranged(body, "text/css")

    def route_u16resume_u16(self):
        self.u16_ranged(b"\xff\xfe" + self.U16_CSS.encode("utf-16-le"))

    def route_u16resume_u8(self):
        self.u16_ranged(self.U16_CSS.encode("utf-8"))

    def u16_send(self, status, body, crange=None):
        self.u16_log(status)
        self.send_response(status)
        self.send_header("Content-Type", "text/css")
        if crange is not None:
            self.send_header("Content-Range", crange)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    # Answers every later request with a 206 that holds the whole new body.
    def route_u16resume_zero(self):
        if self.refetch_pass() == 1:
            self.u16_send(200, b"/* v1 */\n" + self.U16_CSS.encode())
        else:
            body = b"/* v2 */\n" + self.U16_CSS.encode()
            self.u16_send(206, body, "bytes 0-%d/%d" % (len(body) - 1, len(body)))

    # A 206 whose range cannot be used, then a 500 for the whole refetch.
    def route_u16resume_bad(self):
        n = self.refetch_pass()
        if n == 1:
            self.u16_send(200, self.U16_CSS.encode())
        elif n == 2:
            self.u16_send(206, b"xx", "bytes 1-2/100000")
        else:
            self.u16_send(500, b"")

    # 3083: a 206 nobody asked for, with a range the engine cannot use. Pass 1
    # is a plain 200; every later fetch gets the broken 206 with a new body.
    BADPART_V1 = b"BADPART-V1\n" + bytes((i * 7 + 3) % 256 for i in range(3000))
    BADPART_V2 = b"BADPART-V2\n" + bytes((i * 11 + 5) % 256 for i in range(3000))
    BADPART_RANGES = {
        "star": "bytes */%d" % len(BADPART_V2),
        "undershort": "bytes 0-9/10",
        "missing": None,
    }

    def route_badpartial(self, path):
        name = os.path.splitext(os.path.basename(path))[0]
        if self.refetch_pass() == 1:
            self.send_raw(self.BADPART_V1, "application/octet-stream")
            return
        crange = self.BADPART_RANGES[name]
        extra = (("Content-Range", crange),) if crange is not None else ()
        # a short Content-Length, then the whole body
        self.send_response(206, "Partial Content")
        self.send_header("Content-Type", "application/octet-stream")
        for k, v in extra:
            self.send_header(k, v)
        self.send_header("Content-Length", "100")
        self.end_headers()
        self.wfile.write(self.BADPART_V2)

    # 3240: localhost serves an image cut short, and redirects the retry to a
    # file of 127.0.0.1, which then takes over the image's name.
    LEFTOVER_OURS = b"\x89PNG" + bytes((i * 11 + 5) % 256 for i in range(8192))
    LEFTOVER_THEIRS = bytes(b ^ 0x55 for b in LEFTOVER_OURS)

    def leftover_log(self):
        log = os.environ.get("LEFTOVER_LOG")
        if log:
            name = self.path.rsplit("/", 1)[-1]
            rng = self.headers.get("Range", "-")
            ims = "if-modified" if self.headers.get("If-Modified-Since") else "-"
            self.append_log(log, "%s\t%s\t%s\n" % (name, rng, ims))

    LEFTOVER_ONCE = ("ours-flaky.png", "ours-dropy.png", "ours-cutt.png")
    LEFTOVER_ONCE += ("ours-nocut.png", "ours-plain.png", "ours-cutc.png")

    def leftover_cut(self, sent):
        self.send_response(200)
        self.send_header("Content-Type", "image/png")
        self.send_header("Content-Length", str(len(self.LEFTOVER_OURS)))
        self.end_headers()
        self.wfile.write(self.LEFTOVER_OURS[:sent])
        self.close_connection = True

    # #581 without a redirect: cut, an unusable 206, a whole GET cut again,
    # and then the retry resumes from the link's own bytes.
    def route_leftover_c581(self):
        self.leftover_log()
        step = self.refetch_pass()
        if step == 1:
            self.leftover_cut(4096)
        elif step == 2:
            start = 5000  # past what is on disk
            body = self.LEFTOVER_OURS[start:]
            self.send_response(206, "Partial Content")
            self.send_header("Content-Type", "image/png")
            self.send_header("Content-Length", str(len(body)))
            self.send_header(
                "Content-Range",
                "bytes %d-%d/%d"
                % (start, len(self.LEFTOVER_OURS) - 1, len(self.LEFTOVER_OURS)),
            )
            self.end_headers()
            self.wfile.write(body)
        elif step == 3:
            self.leftover_cut(6000)
        else:
            self.send_ranged(self.LEFTOVER_OURS, "image/png")

    def route_leftover_index(self):
        there = "http://localhost:%d/leftover/" % self.server.server_address[1]
        names = ("whole.png", "short.png", "none.png", "done.png", "gone.png")
        names += ("flaky.png", "dropy.png", "cutt.png", "nocut.png", "c581.png")
        names += ("cutc.png",)
        self.send_html("".join('<img src="%s%s">\n' % (there, n) for n in names))

    # The first reply announces one byte more than it sends: whole.png sends
    # the target's full length, short.png part of it, none.png fails instead.
    # done.png and gone.png arrive whole, and redirect only on --update.
    # gone.png then redirects to a closed port. flaky.png, dropy.png and
    # cutt.png are whole.png with a target that fails once: a 500, a reply
    # with no body, and a body cut short. nocut.png is cutt.png with no
    # leftover, like none.png. cutc.png is cutt.png whose target answers the
    # first resume with a whole body cut at 100 bytes.
    def route_leftover_theirs(self):
        name = self.path.rsplit("/", 1)[-1]
        self.leftover_log()
        if self.refetch_pass() > 1:
            here = "http://127.0.0.1:%d/leftover/" % self.server.server_address[1]
            if name == "gone.png":
                here = "http://127.0.0.1:1/leftover/"
            self.send_redirect(here + "ours-" + name)
            return
        if name in ("none.png", "nocut.png"):
            self.send_response(500)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        sent = 4096 if name == "short.png" else len(self.LEFTOVER_THEIRS)
        extra = 0 if name in ("done.png", "gone.png") else 1
        self.send_response(200)
        self.send_header("Content-Type", "image/png")
        self.send_header("Content-Length", str(len(self.LEFTOVER_THEIRS) + extra))
        self.end_headers()
        self.wfile.write(self.LEFTOVER_THEIRS[:sent])
        self.close_connection = True

    # A redirect on the retry saves its target under the source's name, so
    # later errors meet that copy, after two hops for upd2.png. updmov.png
    # redirects only on the update, to a target that fails, so its old bytes
    # are not the target's.
    def route_leftover_updindex(self):
        there = "http://localhost:%d/leftover/" % self.server.server_address[1]
        names = ("upd.png", "upd404.png", "updmov.png", "updctl.png", "upd2.png")
        self.send_html("".join('<img src="%s%s">\n' % (there, n) for n in names))

    def route_leftover_upd(self):
        name = self.path.rsplit("/", 1)[-1]
        self.leftover_log()
        seen = self.refetch_pass()
        here = "http://127.0.0.1:%d/leftover/" % self.server.server_address[1]
        if name == "updctl.png" and seen == 1:
            self.send_ranged(self.LEFTOVER_OURS, "image/png")
            return
        if name == "updmov.png" and seen == 1:
            self.send_ranged(self.LEFTOVER_THEIRS, "image/png")
            return
        if name == "upd2.png" and seen == 2:
            self.send_redirect(here + "updmid.png")
            return
        if name == "updmid.png":
            self.send_redirect(here + "ours-upd2.png")
            return
        if name in ("upd.png", "upd404.png", "updmov.png") and seen == 2:
            self.send_redirect(here + "ours-" + name)
            return
        # a 404 is not retried, so the first error is a 500
        self.send_response(404 if name == "upd404.png" and seen > 2 else 500)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_leftover_ours(self):
        self.leftover_log()
        name = self.path.rsplit("/", 1)[-1]
        step = self.refetch_pass() if name in self.LEFTOVER_ONCE else 0
        first = step == 1
        if name == "ours-cutc.png" and step == 2:
            self.leftover_cut(100)
            return
        if first and name == "ours-flaky.png":
            self.send_response(500)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if first:
            self.leftover_cut(0 if name == "ours-dropy.png" else 4096)
            return
        if self.headers.get("If-Modified-Since") and not self.headers.get("Range"):
            self.send_response(304)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        self.send_ranged(self.LEFTOVER_OURS, "image/png")

    # 3274: a source that fails, then redirects to a target saved under the
    # source's name. The target arrives whole once, then always cut short.
    def route_ownredir_index(self):
        there = "http://localhost:%d/ownredir/" % self.server.server_address[1]
        self.send_html(
            "".join('<img src="%s%s">\n' % (there, n) for n in ("upd.png", "updz.png"))
        )

    def route_ownredir_source(self):
        if self.refetch_pass() % 2 == 1:
            self.send_response(500)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        here = "http://127.0.0.1:%d/ownredir/" % self.server.server_address[1]
        self.send_redirect(here + "ours-" + self.path.rsplit("/", 1)[-1])

    def route_ownredir_target(self):
        body = self.LEFTOVER_OURS
        coded = self.path.endswith("updz.png")
        if coded:
            body = gzip.compress(body)
        first = self.refetch_pass() == 1
        self.send_response(200)
        self.send_header("Content-Type", "image/png")
        if coded:
            self.send_header("Content-Encoding", "gzip")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(
            body if first else body[: 100 if not coded else len(body) // 2]
        )
        self.close_connection = True

    # 256 KB: past stdio's buffer, so the write itself reaches the disk.
    DISKFULL_BIN = b"DISKFULL\n" + b"\x41\x42\x43\x44" * 65536

    # tiny.bin first, so the arm that dooms big.bin has a mirrored file to keep.
    def route_diskfull_index(self):
        self.send_html('\t<a href="tiny.bin">tiny</a>\n\t<a href="big.bin">big</a>\n')

    # 12 bytes: stdio holds them, so only the close reports the full disk.
    def route_diskfull_tiny(self):
        self.send_raw(b"DISKFULL-TINY", "application/octet-stream")

    # The page arm: small.html fits in stdio's buffer, so only fclose fails.
    def route_diskfull_smallindex(self):
        self.send_html('\t<a href="small.html">small</a>\n')

    def route_diskfull_small(self):
        self.send_raw(b"<html><body><p>DISKFULL-SMALL</p></body></html>", "text/html")

    def route_diskfull_big(self):
        self.send_raw(self.DISKFULL_BIN, "application/octet-stream")

    # 8000 bytes: one read completes the body and its write fails.
    def route_diskfull_midindex(self):
        self.send_html('\t<a href="mid.bin">mid</a>\n')

    def route_diskfull_mid(self):
        self.send_raw(b"M" * 8000, "application/octet-stream")

    # Same body, chunked: the failing write lands on the read that completes a
    # chunk, where r.size reaching the chunk end used to erase the error.
    def route_diskfull_chunkedindex(self):
        self.send_html('\t<a href="chunked.bin">chunked</a>\n')

    def route_diskfull_chunked(self):
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command == "HEAD":
            return
        body = b"C" * 4097
        for i in range(0, len(body), 1500):
            chunk = body[i : i + 1500]
            self.wfile.write(b"%X\r\n" % len(chunk) + chunk + b"\r\n")
            self.wfile.flush()
        self.wfile.write(b"0\r\n\r\n")
        self.close_connection = True

    # 100 bytes then an endless stall: stdio holds them, so the interrupted
    # slot's close is the only place the full disk can surface.
    def route_diskfull_stallindex(self):
        self.send_html('\t<a href="stall.bin">stall</a>\n')

    def route_diskfull_stall(self):
        counter = os.environ.get("DISKFULL_COUNTER")
        if counter:
            self.append_log(counter, "x")
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", "100000")  # never delivered
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(b"S" * 100)
            self.wfile.flush()
            try:
                while True:
                    time.sleep(3600)
            except OSError:
                pass

    # A body delivered in two parts, the pause splitting it across two reads:
    # a save nobody can take then fails on the read that ends the body, where
    # r.size has already reached totalsize.
    def route_diskfull_splitindex(self):
        self.send_html('\t<a href="split.bin">split</a>\n')

    def route_diskfull_splitsmallindex(self):
        self.send_html('\t<a href="splitsmall.bin">splitsmall</a>\n')

    def route_diskfull_splitchunkedindex(self):
        self.send_html('\t<a href="splitchunked.bin">splitchunked</a>\n')

    def route_diskfull_split(self):
        self.send_split(8000)

    # Same shape, small enough that stdio holds the whole body: nothing fails
    # until the save is closed.
    def route_diskfull_splitsmall(self):
        self.send_split(100)

    # Same, chunked: the failing write lands on the read completing a chunk,
    # where r.size reaching the chunk end is what erases the error.
    def route_diskfull_splitchunked(self):
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command == "HEAD":
            return
        self.wfile.write(b"1\r\nS\r\n")
        self.wfile.flush()
        time.sleep(1)
        body = b"S" * 7999
        self.wfile.write(b"%X\r\n" % len(body) + body + b"\r\n")
        self.wfile.write(b"0\r\n\r\n")
        self.wfile.flush()
        self.close_connection = True

    def send_split(self, total):
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(total))
        self.end_headers()
        if self.command == "HEAD":
            return
        self.wfile.write(b"S")  # opens the save file; stdio holds this byte
        self.wfile.flush()
        time.sleep(1)
        self.wfile.write(b"S" * (total - 1))  # the read that completes the body
        self.wfile.flush()

    # No Content-Length and no chunking: the body ends with the connection, so
    # totalsize stays -1 and the tail leaves stdio only at the closing flush.
    def route_diskfull_noclenindex(self):
        self.send_html('\t<a href="noclen.bin">noclen</a>\n')

    def route_diskfull_noclen(self):
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(b"DISKFULL-NOCLEN\n" + b"N" * 84)
        self.close_connection = True

    # A gzip-coded asset never reaches the save name as it streams: it spools
    # through ~hts-tmp/<name>.z and is decoded into place afterwards.
    GZ_BODY = b"DISKFULL-GZ\n" + b"\x00\x01\x02\xff" * 16384

    def route_diskfull_gzindex(self):
        self.send_html(
            '\t<a href="gz.bin">gz</a>\n\t<a href="gzpage.html">gzpage</a>\n'
        )

    def route_diskfull_gzbadindex(self):
        self.send_html('\t<a href="gzbad.bin">gzbad</a>\n')

    def route_diskfull_gz(self):
        self.send_coded(gzip.compress(self.GZ_BODY), "application/octet-stream")

    # A gzip stream that cannot be decoded: the control for the spool arms, where
    # a stale errno would read a corrupt body as a full disk.
    def route_diskfull_gzbad(self):
        self.send_coded(self.bad_gzip(self.GZ_BODY), "application/octet-stream")

    def route_diskfull_gzpage(self):
        self.send_coded(
            gzip.compress(b"<html><body><p>DISKFULL-GZPAGE</p></body></html>"),
            "text/html",
        )

    # --- a hub page that fails on the update, taking its children with it --
    # The children are reachable only through hub.html, so an unparsed hub
    # lets the purge unlink them. gone.html is the control that leaves the site.
    HUBFAIL_CHILD = b"<html><body><p>HUBFAIL-CHILD-%d</p></body></html>"

    def route_hubfail_index(self):
        crawl = self.refetch_pass()
        links = '\t<a href="hub.html">hub</a>\n' '\t<a href="leaf.html">leaf</a>\n'
        if crawl <= 2:  # gone.html leaves the site for the third crawl
            links += '\t<a href="gone.html">gone</a>\n'
        if crawl >= 3:  # none of these may hold the third crawl's purge
            links += (
                '\t<a href="missing.html">missing</a>\n'
                '\t<a href="dead.bin">dead</a>\n'
                '\t<a href="dead.html">deadhtml</a>\n'
            )
        self.send_html(links)

    # Control: the site answers, and its answer is that the page is gone. The
    # third crawl must still purge with this in it.
    def route_hubfail_missing(self):
        self.send_error(404)

    # Controls: they fail like the hub but are new on the third crawl, so
    # neither has a subtree to lose. dead.html wears a page's extension.
    def route_hubfail_dead(self):
        self.send_cut_headers()

    # Cuts off both attempts of the caller's second crawl (the request and the
    # one retry --retries=1 buys), then answers again, so the third crawl can
    # show the held-back purge running.
    def route_hubfail_hub(self):
        if 2 <= self.refetch_pass() <= 3:
            self.send_cut_headers()
        else:
            self.send_html(
                '\t<a href="child1.html">c1</a>\n\t<a href="child2.html">c2</a>\n'
            )

    def route_hubfail_child(self):
        n = int(self.path.rstrip(".html")[-1])
        self.send_raw(self.HUBFAIL_CHILD % n, "text/html")

    # Control: linked from the index on both passes, so it is never at risk.
    def route_hubfail_leaf(self):
        self.send_raw(b"<html><body><p>HUBFAIL-LEAF</p></body></html>", "text/html")

    # Control: the index stops linking it on the third crawl, where nothing
    # that failed ever carried links, so that crawl must purge it.
    def route_hubfail_gone(self):
        self.send_raw(b"<html><body><p>HUBFAIL-GONE</p></body></html>", "text/html")

    # --- same, for a hub that answers with a body that will not decode -----
    # A mangled gzip gives up as STATUSCODE_INVALID, not a transport code.
    GZFAIL_HUB = b'<html><body><a href="gzchild.html">c</a></body></html>'

    def route_gzfail_index(self):
        links = '\t<a href="gzhub.html">hub</a>\n'
        if self.refetch_pass() == 1:  # gzgone.html leaves the site afterwards
            links += '\t<a href="gzgone.html">gone</a>\n'
        self.send_html(links)

    def route_gzfail_hub(self):
        body = (
            self.gzipped(self.GZFAIL_HUB)
            if self.refetch_pass() == 1
            else self.bad_gzip(self.GZFAIL_HUB)
        )
        self.send_coded(body, "text/html")

    def route_gzfail_child(self):
        self.send_raw(b"<html><body><p>GZFAIL-CHILD</p></body></html>", "text/html")

    def route_gzfail_gone(self):
        self.send_raw(b"<html><body><p>GZFAIL-GONE</p></body></html>", "text/html")

    # --- same, for a server error the engine would have retried ------------
    ERRFAIL_HUB = b'<html><body><a href="errchild.html">c</a></body></html>'

    def route_errfail_index(self):
        links = '\t<a href="errhub.html">hub</a>\n'
        if self.refetch_pass() == 1:  # errgone.html leaves the site afterwards
            links += '\t<a href="errgone.html">gone</a>\n'
        self.send_html(links)

    # 500 on every attempt of the second crawl: retryable, yet answered, so no
    # transport failure ever reports it.
    def route_errfail_hub(self):
        if self.refetch_pass() == 1:
            self.send_raw(self.ERRFAIL_HUB, "text/html")
        else:
            self.send_error(500)

    def route_errfail_child(self):
        self.send_raw(b"<html><body><p>ERRFAIL-CHILD</p></body></html>", "text/html")

    def route_errfail_gone(self):
        self.send_raw(b"<html><body><p>ERRFAIL-GONE</p></body></html>", "text/html")

    # --- a hub the size cap refuses on update -----------------------------
    BIGFAIL_HUB = b'<html><body><a href="bigchild.html">c</a></body></html>'

    def route_bigfail_index(self):
        links = '\t<a href="bighub.html">hub</a>\n'
        if self.refetch_pass() == 1:  # biggone.html leaves the site afterwards
            links += '\t<a href="biggone.html">gone</a>\n'
        self.send_html(links)

    # Second crawl serves it past the caller's -m,N html cap.
    def route_bigfail_hub(self):
        body = self.BIGFAIL_HUB
        if self.refetch_pass() != 1:
            body += b"<!--" + b"x" * 8192 + b"-->"
        self.send_raw(body, "text/html")

    def route_bigfail_child(self):
        self.send_raw(b"<html><body><p>BIGFAIL-CHILD</p></body></html>", "text/html")

    def route_bigfail_gone(self):
        self.send_raw(b"<html><body><p>BIGFAIL-GONE</p></body></html>", "text/html")

    # --- a file whose gzip body grows past the size cap once decoded --------
    def route_gzbin_index(self):
        links = '\t<a href="data.bin">d</a>\n'
        if self.refetch_pass() == 1:  # gone.html leaves the site afterwards
            links += '\t<a href="gone.html">gone</a>\n'
        self.send_html(links)

    # Later crawls send it coded, under the caller's -m cap until decoded.
    def route_gzbin_data(self):
        if self.refetch_pass() == 1:
            self.send_raw(b"GZBIN-OLD", "application/octet-stream")
            return
        self.send_raw(
            self.gzipped(b"GZBIN-NEW" + b"\0" * 200000),
            "application/octet-stream",
            extra_headers=[
                ("Content-Encoding", "gzip"),
                ("Last-Modified", "Mon, 01 Jan 2024 00:00:00 GMT"),
            ],
        )

    def route_gzbin_gone(self):
        self.send_raw(b"<html><body><p>GZBIN-GONE</p></body></html>", "text/html")

    # --- files that grow past the size cap on update --------------------------
    def route_bigbin_index(self):
        links = '\t<a href="data.bin">d</a>\n\t<a href="stream.bin">s</a>\n'
        links += '\t<a href="switch">w</a>\n'
        if self.refetch_pass() == 1:  # bingone.html leaves the site afterwards
            links += '\t<a href="bingone.html">gone</a>\n'
        self.send_html(links)

    def bigbin_body(self):
        if self.refetch_pass() == 1:
            return b"BIGBIN-OLD" + b"a" * 1000
        return b"BIGBIN-NEW" + b"b" * 20000

    def route_bigbin_data(self):
        self.send_raw(self.bigbin_body(), "application/octet-stream")

    # No Content-Length, so -m cuts it while it is written to disk.
    def route_bigbin_stream(self):
        self.send_unsized(self.bigbin_body(), "application/octet-stream")

    # Binary, over the html cap but under the other, then a page past both.
    def route_bigbin_switch(self):
        if self.refetch_pass() == 1:
            self.send_raw(b"BIGBIN-OLD" + b"a" * 3000, "application/octet-stream")
        else:
            self.send_raw(b"<html>" + b"b" * 20000 + b"</html>", "text/html")

    def route_bigbin_gone(self):
        self.send_raw(b"<html><body><p>BIGBIN-GONE</p></body></html>", "text/html")

    # --- a hub that is a redirect, failing on the update (#1395) ------------
    # rtarget.html and its child reached the mirror through rhub.html alone,
    # and the cached entry for a 301 carries no hypertext type to key on.
    def route_redirfail_index(self):
        links = '\t<a href="rhub.html">hub</a>\n'
        if self.refetch_pass() <= 2:  # rgone.html leaves the site for crawl 3
            links += '\t<a href="rgone.html">gone</a>\n'
        self.send_html(links)

    # Cuts off both attempts of crawl 2, then redirects again for crawl 3.
    def route_redirfail_hub(self):
        if 2 <= self.refetch_pass() <= 3:
            self.send_cut_headers()
        else:
            self.send_response(301, "Moved Permanently")
            self.send_header("Location", "/redirfail/rtarget.html")
            self.send_header("Content-Length", "0")
            self.end_headers()

    def route_redirfail_target(self):
        self.send_raw(
            b"<html><body><p>REDIRFAIL-TARGET</p>"
            b'<a href="rchild.html">c</a></body></html>',
            "text/html",
        )

    def route_redirfail_child(self):
        self.send_raw(b"<html><body><p>REDIRFAIL-CHILD</p></body></html>", "text/html")

    def route_redirfail_gone(self):
        self.send_raw(b"<html><body><p>REDIRFAIL-GONE</p></body></html>", "text/html")

    # --- redirects that arrive once the -#L link table is full -------------
    # Each image moves to another name, so recording its target needs a slot.
    def route_ctxcap_index(self):
        self.send_html("".join('<img src="%s.gif">\n' % n for n in "abc"))

    def route_ctxcap_image(self):
        name = urlsplit(self.path).path.rsplit("/", 1)[1]
        body = b"<html><body>CTXCAP-MOVED-BODY</body></html>"
        self.send_response(301, "Moved Permanently")
        self.send_header("Location", "/ctxcap/moved/" + name)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def route_ctxcap_moved(self):
        self.send_raw(b"GIF89a-CTXCAP-TARGET", "image/gif")

    # --- redirects from one spelling of a URL to another --------------------
    # Another case or a doubled slash gives the same local file, so the save
    # name never stops the chain. Each pair below redirects to its twin without
    # end; chain.gif gains a slash per hop and is served after ALIASLOOP_CHAIN.
    ALIASLOOP_CHAIN = 7
    ALIASLOOP_NEXT = {
        "/aliasloop/slash.gif": "/aliasloop//slash.gif",
        "/aliasloop//slash.gif": "/aliasloop/slash.gif",
        "/aliasloop/case.gif": "/aliasloop/CASE.gif",
        "/aliasloop/CASE.gif": "/aliasloop/case.gif",
        "/aliasloop/page.html": "/aliasloop//page.html",
        "/aliasloop//page.html": "/aliasloop/page.html",
    }

    def route_aliasloop(self):
        path = urlsplit(self.path).path
        chain = re.fullmatch(r"/aliasloop(/+)chain\.gif", path)
        if path == "/aliasloop/index.html":
            self.send_html(
                '<img src="slash.gif">\n<img src="case.gif">\n'
                '<a href="page.html">page</a>\n<img src="chain.gif">\n'
            )
        elif path in self.ALIASLOOP_NEXT:
            self.send_redirect(self.ALIASLOOP_NEXT[path])
        elif chain is None:
            self.send_error(404)
        elif len(chain.group(1)) <= self.ALIASLOOP_CHAIN:
            self.send_redirect("/aliasloop/" + chain.group(1) + "chain.gif")
        else:
            self.send_raw(b"GIF89a-ALIASLOOP-TARGET", "image/gif")

    # --- a hub failing on two consecutive updates (#1395) ------------------
    # Crawl 2 holds the purge on the cached page from crawl 1 and writes no
    # entry of its own, leaving crawl 3 nothing in the cache to key on.
    def route_twicefail_index(self):
        self.send_html('\t<a href="thub.html">hub</a>\n\t<a href="talt.html">alt</a>\n')

    def route_twicefail_hub(self):
        if self.refetch_pass() == 1:
            self.send_html('\t<a href="tchild.html">c</a>\n')
        else:
            self.send_cut_headers()

    # The child's other parent, which stops linking it for crawl 3: only the
    # hub still carries tchild.html then, and only its local copy says so.
    def route_twicefail_alt(self):
        links = '\t<a href="tchild.html">c</a>\n' if self.refetch_pass() <= 2 else ""
        self.send_html(links)

    def route_twicefail_child(self):
        self.send_raw(b"<html><body><p>TWICEFAIL-CHILD</p></body></html>", "text/html")

    # --- negative control: a blob that carries no links (#1395) ------------
    # It fails like the hubs, but as a blob it must not hold the purge.
    def route_binfail_index(self):
        links = '\t<a href="binblob.bin">blob</a>\n'
        if self.refetch_pass() <= 2:  # bingone.html leaves the site for crawl 3
            links += '\t<a href="bingone.html">gone</a>\n'
        self.send_html(links)

    # Fails on crawls 2 and 3: the second failure has no cached entry left, so
    # only the kept copy's name says what it was.
    def route_binfail_blob(self):
        if self.refetch_pass() == 1:
            self.send_raw(
                b"BINFAIL-BLOB\n" + b"\x71\x72\x73\x74" * 256,
                "application/octet-stream",
            )
        else:
            self.send_cut_headers()

    def route_binfail_gone(self):
        self.send_raw(b"<html><body><p>BINFAIL-GONE</p></body></html>", "text/html")

    # --- negative control: a Location on an answered blob (#1395) -----------
    # A 200 carrying a Location: is not a redirect and must not hold the purge.
    def route_locfail_index(self):
        links = '\t<a href="locblob.bin">blob</a>\n'
        if self.refetch_pass() == 1:  # locgone.html leaves the site afterwards
            links += '\t<a href="locgone.html">gone</a>\n'
        self.send_html(links)

    def route_locfail_blob(self):
        if self.refetch_pass() == 1:
            self.send_raw(
                b"LOCFAIL-BLOB\n" + b"\x71\x72\x73\x74" * 256,
                "application/octet-stream",
                extra_headers=[("Location", "/locfail/elsewhere.bin")],
            )
        else:
            self.send_cut_headers()

    def route_locfail_gone(self):
        self.send_raw(b"<html><body><p>LOCFAIL-GONE</p></body></html>", "text/html")

    # --- a hub whose savename is not its URL (#1395) ------------------------
    # dynhub.php mirrors as dynhub.html, so the guard has to read the name the
    # cache recorded rather than the one the URL suggests.
    def route_dynfail_index(self):
        links = '\t<a href="dynhub.php">hub</a>\n'
        if self.refetch_pass() == 1:  # dyngone.html leaves the site afterwards
            links += '\t<a href="dyngone.html">gone</a>\n'
        self.send_html(links)

    def route_dynfail_hub(self):
        if self.refetch_pass() == 1:
            self.send_html('\t<a href="dynchild.html">c</a>\n')
        else:
            self.send_cut_headers()

    def route_dynfail_child(self):
        self.send_raw(b"<html><body><p>DYNFAIL-CHILD</p></body></html>", "text/html")

    def route_dynfail_gone(self):
        self.send_raw(b"<html><body><p>DYNFAIL-GONE</p></body></html>", "text/html")

    # Echo what httrack advertised, so a crawl can assert the header.
    def route_codec_ae(self):
        self.send_raw(
            b"<html><body><p>AE=%s</p></body></html>"
            % self.headers.get("Accept-Encoding", "").encode(),
            "text/html",
        )

    # --- MIME-type exclusion abort (issue #58) -----------------------------
    # A -mime:application/pdf filter must abort the transfer once the header
    # arrives, not download the whole body and discard it.
    def route_mimex_index(self):
        self.send_html(
            '\t<a href="blob.pdf">pdf</a>\n' '\t<a href="real.html">real</a>\n'
        )

    # Aborting after the header keeps the received size far below 1 MB.
    MIMEX_BLOB = b"%PDF-1.4\n" + b"\x00" * (1024 * 1024)

    def route_mimex_blob(self):
        self.send_raw(self.MIMEX_BLOB, "application/pdf")

    def route_mimex_real(self):
        self.send_raw(b"<html><body>real</body></html>", "text/html")

    # --- special chars in URLs across an update (issue #157) ---------------
    # A dotless, accented basename served as text/html (MediaWiki style). The
    # name the first crawl picks (.html) must survive the update pass.
    INTL_NAME = "Instalação_CVS_no_Ubuntu"

    def route_intl_index(self):
        self.send_html('\t<a href="%s">accented</a>\n' % self.INTL_NAME)

    def route_intl_page(self):
        self.send_raw(b"<html><body>accented page</body></html>\n", "text/html")

    # Raw non-ASCII href matrix (#180): each variant declares the page charset
    # differently; the PDF exists only at its exact UTF-8 path, so a
    # mis-decoded link 404s.
    CHARSET_CJK = "统计大数据服务平台.pdf"
    # variant -> (index Content-Type, <head> bytes, href bytes, pdf name)
    CHARSET_VARIANTS = {
        "header": ("text/html; charset=utf-8", b"", CHARSET_CJK.encode(), CHARSET_CJK),
        "meta5": (
            "text/html",
            b'<meta charset="utf-8">',
            CHARSET_CJK.encode(),
            CHARSET_CJK,
        ),
        "metaeq": (
            "text/html",
            b'<meta http-equiv="Content-Type" content="text/html; charset=utf-8">',
            CHARSET_CJK.encode(),
            CHARSET_CJK,
        ),
        "none": ("text/html", b"", CHARSET_CJK.encode(), CHARSET_CJK),
        "latin1hdr": (
            "text/html; charset=iso-8859-1",
            b"",
            CHARSET_CJK.encode(),
            CHARSET_CJK,
        ),
        # latin-1 href: the charset conversion must still apply
        "latin1real": (
            "text/html; charset=iso-8859-1",
            b"",
            "café.pdf".encode("latin-1"),
            "café.pdf",
        ),
        # latin-1 declared by META only, so the meta parser must see it
        "metalatin1": (
            "text/html",
            b'<meta charset="iso-8859-1">',
            "déjà.pdf".encode("latin-1"),
            "déjà.pdf",
        ),
        # latin-1 bytes that form an overlong UTF-8 shape: strict validation
        # must still convert them
        "latin1ovl": (
            "text/html; charset=iso-8859-1",
            b"",
            "À¡x.pdf".encode("latin-1"),
            "À¡x.pdf",
        ),
        # header wins over meta: latin-1 href only resolves if iso-8859-1 is kept
        "priority": (
            "text/html; charset=iso-8859-1",
            b'<meta charset="utf-8">',
            "nuée.pdf".encode("latin-1"),
            "nuée.pdf",
        ),
        "preenc": ("text/html", b"", quote(CHARSET_CJK).encode(), CHARSET_CJK),
        "bom": ("text/html", b"", CHARSET_CJK.encode(), CHARSET_CJK),
    }

    # A file of <root>/footer/, as UTF-8 HTML unless its suffix names another
    # type or none: the footer pairs a declared charset with a meta.
    FOOTER_TYPES = {
        ".atom": "application/atom+xml",
        ".rss": "application/rss+xml",
        ".svg": "image/svg+xml",
        ".xhtml": "application/xhtml+xml",
        ".untyped": None,
    }

    def route_footer(self):
        name = os.path.basename(urlsplit(self.path).path)
        try:
            with open(os.path.join(self.directory, "footer", name), "rb") as f:
                body = f.read()
        except OSError:
            self.send_error(404)
            return
        ctype = self.FOOTER_TYPES.get(os.path.splitext(name)[1], "text/html")
        self.send_raw(body, ctype and ctype + "; charset=utf-8")

    def route_charset(self):
        path = unquote(urlsplit(self.path).path)
        parts = path.split("/")
        if path == "/charset/index.html":
            self.send_html(
                "".join(
                    '\t<a href="%s/index.html">%s</a>\n' % (v, v)
                    for v in self.CHARSET_VARIANTS
                )
            )
            return
        if len(parts) == 4 and parts[2] in self.CHARSET_VARIANTS:
            ctype, head, href, pdf = self.CHARSET_VARIANTS[parts[2]]
            if parts[3] == "index.html":
                body = (
                    b"<html><head>"
                    + head
                    + b'</head><body><a href="'
                    + href
                    + b'">doc</a></body></html>'
                )
                if parts[2] == "bom":
                    body = b"\xef\xbb\xbf" + body
                self.send_raw(body, ctype)
                return
            if parts[3] == pdf:
                self.send_raw(self.FAKE_PDF, "application/pdf")
                return
        self.send_response(404)
        self.send_header("Content-Length", "0")
        self.end_headers()

    # Character references in a query string (#854). CHARREF_LOG collects the
    # request-target the origin saw, plus the parameter count it parses out of
    # it. Per page: a reference the declared charset represents (é, あ) and one
    # it does not (€).
    CHARREF_QUERY = "?a=&euro;&b=&#8364;&c=&eacute;&d=x"
    CHARREF_MB_QUERY = "?a=&#12354;&c=&#12316;&b=&euro;&d=x"
    CHARREF_PAGES = {
        "none": ("text/html", CHARREF_QUERY),
        "utf8": ("text/html; charset=utf-8", CHARREF_QUERY),
        "sjis": ("text/html; charset=shift_jis", CHARREF_MB_QUERY),
        "jis": ("text/html; charset=iso-2022-jp", CHARREF_MB_QUERY),
    }

    def record_charref(self):
        log = os.environ.get("CHARREF_LOG")
        if log:
            fields = [f for f in urlsplit(self.path).query.split("&") if f]
            self.append_log(log, "%s\t%d\n" % (self.path, len(fields)))

    def route_charref(self):
        name = urlsplit(self.path).path[len("/charref/") :]
        variant = name[: -len(".html")] if name.endswith(".html") else ""
        if variant == "index":
            body = "".join(
                '<a href="%s.html">%s</a>' % (v, v) for v in self.CHARREF_PAGES
            )
            self.send_raw(("<html><body>%s</body></html>" % body).encode(), "text/html")
        elif variant in self.CHARREF_PAGES:
            ctype, query = self.CHARREF_PAGES[variant]
            body = '<a href="q%s.html%s">q</a>' % (variant, query)
            self.send_raw(("<html><body>%s</body></html>" % body).encode(), ctype)
        elif variant[1:] in self.CHARREF_PAGES:
            self.send_raw(b"<html><body>q</body></html>", "text/html")
        else:
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()

    # variant -> (Content-Type, title bytes, body bytes); the gb2312 and l1decl
    # titles are valid UTF-8 as bytes, so only the declared charset decodes them
    TITLEENC_PAGES = {
        "u8": (
            "text/html",
            "Café-u8".encode(),
            '<img src="s.svg#café"><a href="né.txt">leaf</a>'.encode(),
        ),
        # latin-1: the guess must still be applied
        "l1": (
            "text/html",
            "Café-l1".encode("latin-1"),
            b'<a href="l1.txt">leaf</a>',
        ),
        "declared": ("text/html; charset=utf-8", "Café-declared".encode(), b"x"),
        "gb2312": ("text/html; charset=gb2312", "图片".encode("gb2312") + b"-gb", b"x"),
        "l1decl": (
            "text/html; charset=iso-8859-1",
            "Ã©".encode("latin-1") + b"-l1d",
            b"x",
        ),
        # EBCDIC encodes '<' as 0x4C: this title carries a tag, yet no '<' byte
        "ibm037": (
            "text/html; charset=IBM037",
            "Cut-037<svg onload=alert(1)>".encode("cp037"),
            b"x",
        ),
    }

    def route_titleenc(self):
        name = unquote(urlsplit(self.path).path)[len("/titleenc/") :]
        variant = name[: -len(".html")] if name.endswith(".html") else None
        if variant in self.TITLEENC_PAGES:
            ctype, title, body = self.TITLEENC_PAGES[variant]
            self.send_raw(
                b"<html><head><title>"
                + title
                + b"</title></head><body>"
                + body
                + b"</body></html>",
                ctype,
            )
            return
        if name == "s.svg":
            self.send_raw(
                (
                    '<svg xmlns="http://www.w3.org/2000/svg">'
                    '<symbol id="café"><rect/></symbol></svg>'
                ).encode(),
                "image/svg+xml",
            )
            return
        if name in ("né.txt", "l1.txt"):
            self.send_raw(b"leaf\n", "text/plain")
            return
        self.send_response(404)
        self.send_header("Content-Length", "0")
        self.end_headers()

    # resume / 416 loop (#206): the first GET stalls after a prefix so the crawl
    # can be interrupted (partial + temp-ref); every later request is 416.
    RESUME_PREFIX = b"PARTIAL-" + b"x" * 4096  # flushed before the stall
    RESUME_LEN = len(RESUME_PREFIX) + 4096  # declared length never delivered
    _resume_started = False

    def route_resume_index(self):
        self.send_html('\t<a href="blob.txt">blob</a>')

    def route_resume(self):
        counter = os.environ.get("RESUME_COUNTER")
        if counter:
            self.append_log(counter, "x")
        log = os.environ.get("RESUME_LOG")
        if log:
            self.append_log(
                log,
                "range=%s referer=%s\n"
                % (self.headers.get("Range"), self.headers.get("Referer")),
            )
        # First GET: stall mid-body so the crawl can be interrupted with a partial.
        if not Handler._resume_started:
            Handler._resume_started = True
            self.send_response(200)
            self.send_header("Content-Type", "image/png")
            self.send_header("Content-Length", str(self.RESUME_LEN))
            self.send_header("Accept-Ranges", "bytes")
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(self.RESUME_PREFIX)
                self.wfile.flush()
                try:
                    while True:
                        time.sleep(3600)
                except OSError:
                    pass
            return
        self.send_response(416, "Requested Range Not Satisfiable")
        self.send_header("Content-Type", "image/png")
        self.send_header("Content-Range", "bytes */%d" % self.RESUME_LEN)
        self.send_header("Content-Length", "0")
        self.end_headers()

    # Always-stall endpoint for 72_watchdog-crawl: never finishes, so the harness
    # watchdog must reap it.
    def route_watchdog_stall(self):
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", "1000000")  # never delivered
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(b"STALL")
            self.wfile.flush()
            try:
                while True:
                    time.sleep(3600)
            except OSError:
                pass

    # C7: stall the first GET (partial + temp-ref), then answer the resume's
    # Range with a bogus 304; httrack must drop the partial and refetch.
    RESUME304_BODY = b"C7DATA--" + bytes((i * 7 + 3) % 256 for i in range(8192))
    _resume304_started = False

    def route_resume304_index(self):
        self.send_html('\t<a href="blob.bin">blob</a>')

    def route_resume304(self):
        counter = os.environ.get("RESUME304_COUNTER")
        if counter:
            self.append_log(counter, "x")
        rng = self.headers.get("Range")
        if not Handler._resume304_started:
            Handler._resume304_started = True
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(self.RESUME304_BODY)))
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("Last-Modified", BIG_LASTMOD)
            self.send_header("ETag", '"c7"')
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(self.RESUME304_BODY[:4096])
                self.wfile.flush()
                try:
                    while True:
                        time.sleep(3600)
                except OSError:
                    pass
            return
        if rng is not None:  # resume request: bogus out-of-protocol 304
            mark = os.environ.get("RESUME304_MARK")
            if mark:
                self.append_log(mark, "z")
            self.send_response(304)
            self.send_header("ETag", '"c7"')
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        # Range-less refetch after the partial is dropped: whole file.
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(self.RESUME304_BODY)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(self.RESUME304_BODY)

    # 444: the first GET stalls after a chunk, so a stop leaves a partial plus
    # its temp-ref; the --continue that follows must come back with a Range.
    STOPRESUME_BODY = b"STOPRSM-" + bytes((i * 13 + 7) % 256 for i in range(8192))
    _stopresume_started = False

    def route_stopresume_index(self):
        self.send_html('\t<a href="blob.bin">blob</a>')

    def route_stopresume(self):
        body = self.STOPRESUME_BODY
        m = re.match(r"bytes=(\d+)-", self.headers.get("Range", "") or "")
        if m and int(m.group(1)) < len(body):
            start = int(m.group(1))
            mark = os.environ.get("STOPRESUME_MARK")
            if mark:
                self.append_log(mark, "%d\n" % start)
            self.send_response(206, "Partial Content")
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header(
                "Content-Range", "bytes %d-%d/%d" % (start, len(body) - 1, len(body))
            )
            self.send_header("Content-Length", str(len(body) - start))
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(body[start:])
            return
        if not Handler._stopresume_started and self.command != "HEAD":
            Handler._stopresume_started = True
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("Last-Modified", BIG_LASTMOD)
            self.send_header("ETag", '"444"')
            self.end_headers()
            self.wfile.write(body[:4096])
            self.wfile.flush()
            try:
                while True:
                    time.sleep(3600)
            except OSError:
                pass
            return
        # A range-less re-get, or one asking past the end: the whole body.
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Accept-Ranges", "bytes")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    # A 206 resume must honor the server's Content-Range (#198). flaky.bin
    # resumes OVERLAP_EARLY bytes early, and full.bin is the one-shot reference.
    OVERLAP_BLOB = b"%PDF-1.4\n" + bytes((i * 37 + 11) % 256 for i in range(8000))
    OVERLAP_EARLY = 8
    OVERLAP_PREFIX_LEN = 4000  # flushed before the stall
    _overlap_started = False

    def route_overlap_index(self):
        self.send_html('\t<a href="flaky.bin">flaky</a>\n\t<a href="full.bin">full</a>')

    def route_overlap_full(self):
        self.send_raw(self.OVERLAP_BLOB, "application/octet-stream")

    def route_overlap(self):
        counter = os.environ.get("OVERLAP_COUNTER")
        if counter:
            self.append_log(counter, "x")
        blob = self.OVERLAP_BLOB
        rng = self.headers.get("Range")
        # First GET: stream a prefix then stall, so the crawl can be interrupted
        # mid-body (partial + temp-ref on disk).
        if rng is None and not Handler._overlap_started:
            Handler._overlap_started = True
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(blob)))
            self.send_header("Accept-Ranges", "bytes")
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(blob[: self.OVERLAP_PREFIX_LEN])
                self.wfile.flush()
                try:
                    while True:
                        time.sleep(3600)
                except OSError:
                    pass
            return
        if rng is None:  # no resume request: serve the whole file
            return self.route_overlap_full()
        # Resume: honor the Range, but back up OVERLAP_EARLY bytes.
        start = (
            int(rng[len("bytes=") :].split("-")[0]) if rng.startswith("bytes=") else 0
        )
        start = max(0, start - self.OVERLAP_EARLY)
        # Signal that the resume Range -> 206 path actually fired, so the test
        # can prove it was exercised (not a silent full re-download).
        resumed = os.environ.get("OVERLAP_RESUMED")
        if resumed:
            self.append_log(resumed, "x")
        part = blob[start:]
        self.send_response(206, "Partial Content")
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(part)))
        self.send_header(
            "Content-Range", "bytes %d-%d/%d" % (start, len(blob) - 1, len(blob))
        )
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(part)

    # C2: a 206 whose range ends at INT64_MAX must not overflow crange+1.
    CRANGE206_BODY = b"CR206DAT" + bytes((i * 5 + 1) % 256 for i in range(6000))
    _crange206_started = False

    def route_crange206_index(self):
        self.send_html('\t<a href="blob.bin">blob</a>')

    def route_crange206(self):
        rng = self.headers.get("Range")
        if not Handler._crange206_started:
            Handler._crange206_started = True
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(self.CRANGE206_BODY)))
            self.send_header("Accept-Ranges", "bytes")
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(self.CRANGE206_BODY[:3000])
                self.wfile.flush()
                try:
                    while True:
                        time.sleep(3600)
                except OSError:
                    pass
            return
        if rng is not None:  # resume: hostile 206, Content-Range end = INT64_MAX
            self.send_response(206, "Partial Content")
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(self.CRANGE206_BODY)))
            self.send_header("Content-Range", "bytes 0-9223372036854775807/1")
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(self.CRANGE206_BODY)
            return
        # range-less refetch after the bad range is rejected: whole file.
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(self.CRANGE206_BODY)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(self.CRANGE206_BODY)

    # C2 memory branch: a resume answered with a 206 that lies text/html (so the
    # resume buffers in memory) plus a matching INT64_MAX Content-Length would
    # overflow the buffer-size add. Stall first, then send that hostile 206.
    _crange206mem_started = False

    def route_crange206mem_index(self):
        self.send_html('\t<a href="blob.bin">blob</a>')

    def route_crange206mem(self):
        rng = self.headers.get("Range")
        if not Handler._crange206mem_started:
            Handler._crange206mem_started = True
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(self.CRANGE206_BODY)))
            self.send_header("Accept-Ranges", "bytes")
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(self.CRANGE206_BODY[:3000])
                self.wfile.flush()
                try:
                    while True:
                        time.sleep(3600)
                except OSError:
                    pass
            return
        if rng is not None:  # resume: text/html + matching INT64_MAX Content-Length
            self.send_response(206, "Partial Content")
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", "9223372036854775807")
            self.send_header(
                "Content-Range", "bytes 0-9223372036854775806/9223372036854775807"
            )
            self.end_headers()
            return  # the overflow is computed before any body read
        # range-less refetch after the resume is rejected: whole file.
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(self.CRANGE206_BODY)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(self.CRANGE206_BODY)

    # #581/#1052: an interrupted download leaves a partial plus a temp-ref, and
    # the resume is answered with a Content-Range starting past what is on disk.
    # The "loop" variant keeps answering unusably even without a Range, so only
    # the one-shot latch can end the crawl.
    RESUME206_BODY = b"RSM206DT" + bytes((i * 7 + 3) % 256 for i in range(6000))
    RESUME206_HAVE = 3000
    _resume206_started = set()

    def _resume206_stall(self, content_type="application/octet-stream"):
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(self.RESUME206_BODY)))
        self.send_header("Accept-Ranges", "bytes")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(self.RESUME206_BODY[: self.RESUME206_HAVE])
            self.wfile.flush()
            try:
                while True:
                    time.sleep(3600)
            except OSError:
                pass

    def _resume206_unusable(self):
        start = self.RESUME206_HAVE + 2000  # past what is on disk
        body = self.RESUME206_BODY[start:]
        self.send_response(206, "Partial Content")
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(body)))
        self.send_header(
            "Content-Range",
            "bytes %d-%d/%d"
            % (start, len(self.RESUME206_BODY) - 1, len(self.RESUME206_BODY)),
        )
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def _resume206_whole(self):
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(self.RESUME206_BODY)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(self.RESUME206_BODY)

    def route_resume206_index(self):
        self.send_html('\t<a href="blob.bin">blob</a>')

    def route_resume206(self):
        if "plain" not in Handler._resume206_started:
            Handler._resume206_started.add("plain")
            return self._resume206_stall()
        if self.headers.get("Range") is not None:
            return self._resume206_unusable()
        return self._resume206_whole()

    def route_resume206rm_index(self):
        self.send_html('\t<a href="clip.rm">clip</a>')

    # A parsed type, so only its temp-ref lets the resume reuse the partial.
    def route_resume206rm(self):
        if self.path not in Handler._resume206_started:
            Handler._resume206_started.add(self.path)
            return self._resume206_stall("audio/x-pn-realaudio")
        self.send_ranged(self.RESUME206_BODY, "audio/x-pn-realaudio")

    def route_resume206loop_index(self):
        self.send_html('\t<a href="blob.bin">blob</a>')

    def route_resume206loop(self):
        if "loop" not in Handler._resume206_started:
            Handler._resume206_started.add("loop")
            return self._resume206_stall()
        return self._resume206_unusable()  # unusable forever, Range or not

    # An unusable 206 alternates with a redirect to a case-different alias, and
    # a latch lost on that hop would buy a free restart every round (#1052).
    _alias206_count = 0

    def route_alias206_index(self):
        self.send_html('\t<a href="Blob.bin">blob</a>')

    def _alias206(self, other):
        Handler._alias206_count += 1
        if Handler._alias206_count % 2:
            return self._resume206_unusable()
        self.send_response(301, "Moved Permanently")
        self.send_header("Location", "/alias206/" + other)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_alias206_upper(self):
        self._alias206("blob.bin")

    def route_alias206_lower(self):
        self._alias206("Blob.bin")

    # error pages / 0-byte files (#17): -o0 ("no error pages") must keep 4xx/5xx
    # bodies off disk; a genuine 0-byte 200 is a valid file and stays.
    def route_errpage_index(self):
        self.send_html(
            '\t<a href="good.html">good</a>\n'
            '\t<a href="missing.html">missing</a>\n'
            '\t<a href="empty.html">empty</a>\n'
        )

    def route_errpage_good(self):
        self.send_raw(b"<html><body>good page</body></html>\n", "text/html")

    def route_errpage_missing(self):
        self.send_html("\t404 error body", status=404, extra_status="Not Found")

    def route_errpage_empty(self):
        self.send_raw(b"", "text/html")

    # broken Content-Length (#32/#41): declared size != bytes sent. httrack
    # warns "incomplete transfer" and skips the cache unless -%B.
    def route_size_index(self):
        self.send_html('\t<a href="oversize.bin">over</a>\n')

    def route_size_oversize(self):
        body = b"A" * 100
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(body) - 2))  # lie: too short
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    # -%N0 probes each .php with a HEAD, whose header size is not the page's
    # Content-Length (3058); cut.php then truncates its GET body.
    def route_headprobe_index(self):
        self.send_html(
            '\t<a href="big.php">big</a> <a href="cut.php">cut</a>'
            ' <a href="moved.php">moved</a> <a href="small.php">small</a>\n'
        )

    def route_headprobe_big(self):
        self.send_raw(b"<html><body>" + b"x" * 5000 + b"</body></html>\n", "text/html")

    def route_headprobe_cut(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", "5000")
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(b"<html><body>" + b"y" * 88)

    def route_headprobe_small(self):
        self.send_raw(b"tiny page\n", "text/html")

    def route_headprobe_moved(self):
        self.send_raw(b"m" * 600, "text/html", (("Location", "big.php"),), status=302)

    def route_chunked_index(self):
        self.send_html('\t<a href="page.html">chunked</a>\n')

    def route_chunked_page(self):
        # Transfer-Encoding: chunked over many small chunks: drives the engine's
        # chunk automaton (htsback.c). The mirrored file must equal the joined
        # chunk bodies, so the 2GB in-RAM cap doesn't fire on ordinary traffic.
        blob = big_html("chunked", "<p>" + "chunk-body " * 300 + "</p>")
        self.protocol_version = "HTTP/1.1"
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command == "HEAD":
            return
        step = 64
        for off in range(0, len(blob), step):
            piece = blob[off : off + step]
            self.wfile.write(b"%X\r\n" % len(piece) + piece + b"\r\n")
        self.wfile.write(b"0\r\n\r\n")

    # Transfer-Encoding as a coding list: chunked is the final coding (2455).
    TELIST = {
        "plain": "chunked",
        "gzip": "gzip, chunked",
        "spaced": "gzip ,  Chunked ",
    }

    def route_telist(self, path):
        name = path.rsplit("/", 1)[-1].split(".")[0]
        if name == "index":
            self.send_html(
                "".join('\t<a href="%s.bin">%s</a>\n' % (k, k) for k in self.TELIST)
            )
            return
        coding = self.TELIST[name]
        body = b"TELIST-%s-BODY\n" % name.encode()
        codings = [c.strip().lower() for c in coding.split(",")]
        if "gzip" in codings[: codings.index("chunked")]:
            body = gzip.compress(body, mtime=0)
        self.protocol_version = "HTTP/1.1"
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Transfer-Encoding", coding)
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command == "HEAD":
            return
        if codings[-1] == "chunked":
            self.wfile.write(b"%X\r\n" % len(body) + body + b"\r\n0\r\n\r\n")
        else:
            self.wfile.write(body)
        self.close_connection = True

    # Bodies under a gzip or deflate transfer coding, which httrack must
    # remove before it saves them (2467): name -> (Transfer-Encoding,
    # Content-Encoding).
    TECODE = {
        "gzip": ("gzip", None),
        "xgzip": ("x-gzip", None),
        "gzipchunked": ("gzip, chunked", None),
        "deflatechunked": ("deflate, chunked", None),
        "both": ("gzip, chunked", "gzip"),
        "pkg": ("gzip, chunked", "gzip"),
        "chunkedgzip": ("chunked, gzip", None),
        "compress": ("compress, chunked", None),
    }
    # Pages crawled apart from the index, each for one behaviour of 2467.
    TECODE_PAGES = {
        "resume": ("resumete.bin", "resumece.bin"),
        "more": (
            "sniff.jpg",
            "sniffboth.jpg",
            "bad.bin",
            "badcompress.bin",
            "unknownce.bin",
            "bomb.bin",
        ),
        "headprobe": ("probe.php",),
        "zstd": ("zstdgzip.html", "zstdsniff.jpg"),
        "layer": ("padded.bin", "lone.bin"),
    }
    # 8 MB of zeros coded twice is about 100 bytes: one layer's ratio passes it.
    TECODE_BOMB = gzip.compress(gzip.compress(b"\0" * (8 << 20), mtime=0), mtime=0)
    TECODE_CORRUPT = b"\x1f\x8b\x08\x00" + b"\xff" * 64

    def send_te(self, coding, content_coding, body, ctype, status=200, extra=()):
        """Send body, already coded, under these codings, delimited by the close."""
        self.protocol_version = "HTTP/1.1"
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Transfer-Encoding", coding)
        if content_coding:
            self.send_header("Content-Encoding", content_coding)
        for name, value in extra:
            self.send_header(name, value)
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)
        self.close_connection = True

    def route_tecode_resume(self, name):
        body = b"TECODE-%s-BODY\n" % name.encode() * 40
        m = re.match(r"bytes=(\d+)-", self.headers.get("Range") or "")
        if not m:
            self.send_raw(body, "application/octet-stream")
            return
        # the rest of the file, coded, which can not be appended as it is
        start = int(m.group(1))
        crange = ("Content-Range", "bytes %d-%d/%d" % (start, len(body) - 1, len(body)))
        coded = gzip.compress(body[start:], mtime=0)
        if name == "resumete":
            self.send_te("gzip", None, coded, "application/octet-stream", 206, [crange])
            return
        self.send_response(206, "Partial Content")
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Encoding", "gzip")
        self.send_header(*crange)
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(coded)
        self.close_connection = True

    def route_tecode(self, path):
        name = path.rsplit("/", 1)[-1].split(".")[0]
        ctype = "application/octet-stream"
        content_coding = None
        if name == "index" or name in self.TECODE_PAGES:
            coding = "gzip, chunked"
            links = self.TECODE_PAGES.get(name) or [
                "%s.%s" % (k, "gz" if k == "pkg" else "bin") for k in self.TECODE
            ]
            body = "".join('<a href="%s">%s</a>\n' % (k, k) for k in links).encode()
            body = b"<html><body>\n%s</body></html>\n" % body
            ctype = "text/html"
        elif name in ("resumete", "resumece"):
            self.route_tecode_resume(name)
            return
        elif name == "zstdgzip":
            # unlisted, for builds with zstd: two codecs make the order visible
            coding, content_coding = "gzip, chunked", "zstd"
            body = self.CODEC_ZSTD
            ctype = "text/html"
        elif name in ("sniff", "sniffboth"):
            # declared png, a jpeg once decoded: only the sniff keeps .jpg
            coding, body, ctype = "gzip", self.FAKE_JPEG, "image/png"
            content_coding = "gzip" if name == "sniffboth" else None
        elif name == "zstdsniff":
            # a zstd frame of one raw block: the order of the layers shows
            jpeg = self.FAKE_JPEG
            block = ((len(jpeg) << 3) | 1).to_bytes(3, "little")
            coding, content_coding, ctype = "gzip", "zstd", "image/png"
            body = b"\x28\xb5\x2f\xfd\x20" + bytes([len(jpeg)]) + block + jpeg
        elif name in ("bad", "badcompress"):
            content_coding = "compress" if name == "badcompress" else None
            self.send_te("gzip", content_coding, self.TECODE_CORRUPT, ctype)
            return
        elif name == "unknownce":
            coding, content_coding = "gzip", "compress"
            body = b"TECODE-%s-BODY\n" % name.encode() * 40
        elif name == "bomb":
            self.send_te("gzip", "gzip", self.TECODE_BOMB, ctype)
            return
        elif name == "padded":
            # a gzip member opening with 200 KB of empty stored blocks, which the
            # transfer coding folds away: little sent, little saved, much between
            body = b"TECODE-padded-BODY\n" * 40
            raw = zlib.compressobj(wbits=-15)
            member = b"\x1f\x8b\x08\0\0\0\0\0\0\xff" + b"\0\0\0\xff\xff" * 40000
            member += raw.compress(body) + raw.flush()
            member += struct.pack("<II", zlib.crc32(body), len(body))
            self.send_te("gzip", "gzip", gzip.compress(member, mtime=0), ctype)
            return
        elif name == "lone":
            # as large as padded between its layers, but with no content coding
            coding, body = "gzip", b"\0" * 200000
        elif name == "probe":
            # the HEAD -%N0 sends finds the move: it has no body to decode
            body = b"5\r\nmoved\r\n0\r\n\r\n"
            loc = [("Location", "probed.html")]
            self.send_te("compress, chunked", None, body, "text/html", 301, loc)
            return
        elif name == "probed":
            coding, ctype = "gzip", "text/html"
            body = b"<html>TECODE-probe-BODY</html>\n"
        elif name == "big":
            # small at each layer but the last, which -m must still bound
            coding, content_coding = "gzip, chunked", "gzip"
            body = b"TECODE-big-BODY\n" * 2000
        else:
            coding, content_coding = self.TECODE[name]
            body = b"TECODE-%s-BODY\n" % name.encode() * 40
        if content_coding == "gzip":
            body = gzip.compress(body, mtime=0)
        for c in (c.strip() for c in coding.split(",")):
            if c in ("gzip", "x-gzip"):
                body = gzip.compress(body, mtime=0)
            elif c == "deflate":
                body = zlib.compress(body)
            elif c == "chunked":
                body = b"%X\r\n" % len(body) + body + b"\r\n0\r\n\r\n"
        self.send_te(coding, content_coding, body, ctype)

    # A coding list not ending in chunked runs to the close, so the
    # Content-Length and the keep-alive here are lies (2455).
    TECLOSE_SMUGGLED = b"HTTP/1.1 200 OK\r\nContent-Length: 8\r\n\r\nSMUGGLED"

    def route_teclose(self, path):
        if path.endswith("/index.html"):
            self.send_html(
                '<a href="first.bin">1</a>\n<a href="second.html">2</a>\n'
                '<a href="nobody.bin">3</a>\n'
            )
            return
        if path.endswith("/nobody.bin"):
            # a 204 has no body whatever its TE says, so the client must not wait
            self.protocol_version = "HTTP/1.1"
            self.send_response(204)
            self.send_header("Content-Length", "0")
            self.send_header("Transfer-Encoding", "gzip")
            self.send_header("Connection", "keep-alive")
            self.end_headers()
            return
        if path.endswith("/second.html"):
            body = b"<html><body>TECLOSE-SECOND</body></html>\n"
            self.send_raw(body, "text/html", (("Connection", "keep-alive"),))
            return
        self.protocol_version = "HTTP/1.1"
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        hello = gzip.compress(b"HELLO", mtime=0)
        self.send_header("Transfer-Encoding", "gzip")
        self.send_header("Content-Length", str(len(hello)))
        self.send_header("Connection", "keep-alive")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(hello)
            self.wfile.flush()
            # late, so a client that trusted the length reads it as the next reply
            time.sleep(0.5)
            self.wfile.write(self.TECLOSE_SMUGGLED)
            self.wfile.flush()
        # a client reading to the close waits this long
        self.connection.settimeout(1)

    # #840: a chunked stream cut before its terminating zero-length chunk.
    CHUNKTRUNC_V1 = b"<html><body><p>CHUNKTRUNC-PAGE-V1</p></body></html>"
    CHUNKTRUNC_V2 = b"<html><body><p>CHUNKTRUNC-PAGE-V2</p></body></html>"

    CHUNKTRUNC_BIN_V1 = b"CHUNKTRUNC-BIN-V1\n" + b"\x07\x08\x09\xfe" * 8192
    CHUNKTRUNC_BIN_V2 = b"CHUNKTRUNC-BIN-V2\n" + b"\x17\x18\x19\xee" * 8192

    def route_chunktrunc_index(self):
        self.send_html(
            '\t<a href="page.html">page</a>\n'
            '\t<a href="always.html">always</a>\n'
            '\t<a href="stay.html">stay</a>\n'
            '\t<a href="file.bin">file</a>\n'
            '\t<a href="always.bin">alwaysbin</a>\n'
            '\t<a href="hostile.html">hostile</a>\n'
            '\t<a href="huge.html">huge</a>\n'
            '\t<a href="reset.bin">reset</a>\n'
        )

    def send_chunked(self, body, terminate, ctype="text/html; charset=utf-8"):
        self.protocol_version = "HTTP/1.1"
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command == "HEAD":
            return
        try:
            self.wfile.write(b"%X\r\n" % len(body) + body + b"\r\n")
            if terminate:
                self.wfile.write(b"0\r\n\r\n")
            self.wfile.flush()
        except OSError:
            pass
        self.close_connection = True

    def route_chunktrunc_page(self):
        if self.refetch_pass() == 1:
            self.send_chunked(self.CHUNKTRUNC_V1, True)
        else:
            self.send_chunked(self.CHUNKTRUNC_V2, False)

    # Same over the direct-to-disk path: the update pass delivers half the new
    # body and never terminates it.
    def route_chunktrunc_file(self):
        octet = "application/octet-stream"
        if self.refetch_pass() == 1:
            self.send_chunked(self.CHUNKTRUNC_BIN_V1, True, octet)
        else:
            half = self.CHUNKTRUNC_BIN_V2[: len(self.CHUNKTRUNC_BIN_V2) // 2]
            self.send_chunked(half, False, octet)

    # Truncated on every pass, so a first crawl has nothing good to fall back on.
    def route_chunktrunc_always(self):
        self.send_chunked(b"<html><body><p>CHUNKTRUNC-ALWAYS</p></body></html>", False)

    def route_chunktrunc_alwaysbin(self):
        self.send_chunked(
            b"CHUNKTRUNC-ALWAYSBIN\n" + b"\x27\x28\x29\xde" * 1000,
            False,
            "application/octet-stream",
        )

    # Control: terminated on both passes, so a normal --update still lands.
    def route_chunktrunc_stay(self):
        v = 1 if self.refetch_pass() == 1 else 2
        self.send_chunked(b"<html><body><p>CHUNKSTAY-V%d</p></body></html>" % v, True)

    # The update pass declares a chunk of 0x80000000, which sscanf("%x") lands in
    # an int as INT_MIN: it must not read as the terminating chunk, and the sum
    # it drives negative must not read as a complete body either.
    def route_chunktrunc_hostile(self):
        if self.refetch_pass() == 1:
            self.send_chunked(b"<html><body><p>CHUNKHOSTILE-V1</p></body></html>", True)
            return
        self.protocol_version = "HTTP/1.1"
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command == "HEAD":
            return
        try:
            self.wfile.write(b"80000000\r\n")
            self.wfile.flush()
        except OSError:
            pass
        self.close_connection = True

    # The chunk path must refuse a size of INT32_MAX before a 2 GiB realloc.
    def route_chunktrunc_huge(self):
        self.protocol_version = "HTTP/1.1"
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command == "HEAD":
            return
        try:
            self.wfile.write(b"7fffffff\r\n")
            self.wfile.flush()
        except OSError:
            pass
        self.close_connection = True

    # #855: a trailer section after the terminating zero-length chunk.
    def send_chunked_trailed(self, body, trailers, ctype="text/html; charset=utf-8"):
        self.protocol_version = "HTTP/1.1"
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command == "HEAD":
            return
        try:
            half = len(body) // 2
            for piece in (body[:half], body[half:]):
                self.wfile.write(b"%X\r\n" % len(piece) + piece + b"\r\n")
            self.wfile.write(
                b"0\r\n" + b"".join(t + b"\r\n" for t in trailers) + b"\r\n"
            )
            self.wfile.flush()
        except OSError:
            pass
        self.close_connection = True

    def route_chunktrail_index(self):
        self.send_html(
            '\t<a href="one.html">one</a>\n'
            '\t<a href="many.html">many</a>\n'
            '\t<a href="none.html">none</a>\n'
            '\t<a href="huge.html">huge</a>\n'
            '\t<a href="bogus.html">bogus</a>\n'
            '\t<a href="eof.html">eof</a>\n'
            '\t<a href="file.bin">file</a>\n'
        )

    def route_chunktrail_one(self):
        self.send_chunked_trailed(
            b"<html><body><p>CHUNKTRAIL-ONE</p></body></html>", [b"X-Foo: bar"]
        )

    # Spans several reads: longer than the reader's 256 bytes per call.
    def route_chunktrail_many(self):
        self.send_chunked_trailed(
            b"<html><body><p>CHUNKTRAIL-MANY</p></body></html>",
            [b"X-Field-%02d: %s" % (n, b"v" * 40) for n in range(20)],
        )

    # Control: same body, no trailer section.
    def route_chunktrail_none(self):
        self.send_chunked_trailed(
            b"<html><body><p>CHUNKTRAIL-NONE</p></body></html>", []
        )

    # Past HTS_LINE_BLOCK_SIZE: the discard stays bounded, so the transfer drops.
    def route_chunktrail_huge(self):
        self.send_chunked_trailed(
            b"<html><body><p>CHUNKTRAIL-HUGE</p></body></html>",
            [b"X-Bloat-%04d: %s" % (n, b"w" * 100) for n in range(160)],
        )

    # Only the terminating chunk opens the section, so junk in a data chunk's
    # own CRLF stays a framing error.
    def route_chunktrail_bogus(self):
        self.protocol_version = "HTTP/1.1"
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command == "HEAD":
            return
        try:
            body = b"<html><body><p>CHUNKTRAIL-BOGUS</p></body></html>"
            self.wfile.write(b"%X\r\n" % len(body) + body + b"X-Foo: bar\r\n")
            self.wfile.write(b"0\r\n\r\n")
            self.wfile.flush()
        except OSError:
            pass
        self.close_connection = True

    # Body complete, then EOF before the blank line closing the section. The
    # terminating chunk already arrived, so the payload stands.
    def route_chunktrail_eof(self):
        self.protocol_version = "HTTP/1.1"
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command == "HEAD":
            return
        try:
            body = b"<html><body><p>CHUNKTRAIL-EOF</p></body></html>"
            self.wfile.write(b"%X\r\n" % len(body) + body + b"\r\n")
            self.wfile.write(b"0\r\nX-Checksum: deadbeef\r\n")
            self.wfile.flush()
        except OSError:
            pass
        self.close_connection = True

    # The direct-to-disk path, where the body never sits in memory.
    def route_chunktrail_file(self):
        self.send_chunked_trailed(
            b"CHUNKTRAIL-BIN\n" + b"\x41\x42\x43\xfd" * 4096,
            [b"X-Checksum: 0badc0de", b"X-Done: 1"],
            "application/octet-stream",
        )

    # A chunked body split into small pieces, so the announced total crosses the
    # -m ceiling mid-transfer rather than on the first chunk.
    def send_chunked_pieces(
        self, body, ctype, piece=512, cut=False, hold=False, status=200, location=None
    ):
        self.protocol_version = "HTTP/1.1"
        self.send_response(status)
        if location is not None:
            self.send_header("Location", location)
        self.send_header("Content-Type", ctype)
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command == "HEAD":
            return

        def write():
            for off in range(0, len(body), piece):
                part = body[off : off + piece]
                self.wfile.write(b"%X\r\n" % len(part) + part + b"\r\n")
            if not cut and not hold:
                self.wfile.write(b"0\r\n\r\n")

        self.send_then_hold(write, hold)

    # Send, then with hold wait for the client: log HELD-HUNGUP or HELD-TIMEOUT.
    def send_then_hold(self, write, hold):
        outcome = "HUNGUP"
        try:
            write()
            self.wfile.flush()
            if hold:
                self.connection.settimeout(30)
                while self.connection.recv(4096):
                    pass
        except socket.timeout:
            outcome = "TIMEOUT"
        except OSError:
            pass
        if hold:
            sys.stderr.write("HELD-%s %s\n" % (outcome, self.path))
            sys.stderr.flush()
        self.close_connection = True

    def route_chunkoom_index(self):
        self.send_html(
            '\t<a href="mem.html">mem</a>\n' '\t<a href="after.html">after</a>\n'
        )

    # A chunk announcing 0x70000000 passes hts_inmem_size_fits() and fails the
    # allocation under any sane RLIMIT_AS, with no body to send for it. The
    # first chunk is real, so there is a buffer to lose (#1708).
    def route_chunkoom_mem(self):
        self.protocol_version = "HTTP/1.1"
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command == "HEAD":
            return
        body = b"<html><body><p>CHUNKOOM-MEM</p></body></html>"
        try:
            self.wfile.write(b"%X\r\n" % len(body) + body + b"\r\n")
            self.wfile.write(b"70000000\r\n")
            self.wfile.flush()
        except OSError:
            pass
        self.close_connection = True

    # Control: the crawl has to carry on past the refused transfer.
    def route_chunkoom_after(self):
        self.send_html("<p>CHUNKOOM-AFTER</p>")

    def route_chunkcap_index(self):
        self.send_html(
            '\t<a href="under.bin">under</a>\n'
            '\t<a href="exact.bin">exact</a>\n'
            '\t<a href="over.bin">over</a>\n'
            '\t<a href="plain.bin">plain</a>\n'
            '\t<a href="plainover.bin">plainover</a>\n'
            '\t<a href="flood.bin">flood</a>\n'
            '\t<a href="under.html">underhtml</a>\n'
            '\t<a href="over.html">overhtml</a>\n'
        )

    def route_chunkcap_under(self):
        self.send_chunked_pieces(
            chunkcap_body(b"UNDER", CHUNKCAP_LIMIT - 1000), CHUNKCAP_BIN
        )

    # Control: the same bytes under a Content-Length, to compare byte for byte.
    def route_chunkcap_plain(self):
        self.send_raw(chunkcap_body(b"UNDER", CHUNKCAP_LIMIT - 1000), CHUNKCAP_BIN)

    # The ceiling itself is allowed: istoobig() refuses only what exceeds it.
    def route_chunkcap_exact(self):
        self.send_chunked_pieces(chunkcap_body(b"EXACT", CHUNKCAP_LIMIT), CHUNKCAP_BIN)

    def route_chunkcap_over(self):
        self.send_chunked_pieces(
            chunkcap_body(b"OVER", CHUNKCAP_LIMIT + 1), CHUNKCAP_BIN
        )

    # Past the ceiling and then cut, with no terminating chunk: only a refusal
    # raised as the announced total grows ever sees this one.
    def route_chunkcap_flood(self):
        self.send_chunked_pieces(
            chunkcap_body(b"FLOOD", CHUNKCAP_LIMIT * 2), CHUNKCAP_BIN, cut=True
        )

    # Control: one byte over under a Content-Length, refused by the header path.
    def route_chunkcap_plainover(self):
        self.send_raw(chunkcap_body(b"OVER", CHUNKCAP_LIMIT + 1), CHUNKCAP_BIN)

    # text/html stays in memory, which is the growing realloc the cap bounds.
    def route_chunkcap_underhtml(self):
        self.send_chunked_pieces(
            chunkcap_body(b"UNDERHTML", CHUNKCAP_LIMIT - 1000), CHUNKCAP_HTML
        )

    def route_chunkcap_overhtml(self):
        self.send_chunked_pieces(
            chunkcap_body(b"OVERHTML", CHUNKCAP_LIMIT + 1), CHUNKCAP_HTML
        )

    # Send a body with no length, ended by closing the connection (#2833).
    def send_unsized(self, body, ctype, hold=False, status=200, location=None):
        self.protocol_version = "HTTP/1.0"
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        if location is not None:
            self.send_header("Location", location)
        self.end_headers()
        if self.command == "HEAD":
            return
        self.send_then_hold(lambda: self.wfile.write(body), hold)

    def route_maxclose_index(self):
        self.send_html(
            "".join(
                '\t<a href="%s">%s</a>\n' % (name, name)
                for name in (
                    "under.html",
                    "exact.html",
                    "over.html",
                    "held.html",
                    "sized.html",
                    "under.bin",
                    "mid.bin",
                    "over.bin",
                    "held.bin",
                )
            )
        )

    def maxclose_type(self):
        return CHUNKCAP_HTML if self.path.endswith(".html") else CHUNKCAP_BIN

    def route_maxclose_under(self):
        body = chunkcap_body(b"UNDER", MAXCLOSE_LIMIT - 1000)
        self.send_unsized(body, self.maxclose_type())

    # The ceiling itself is allowed: istoobig() refuses only what exceeds it.
    def route_maxclose_exact(self):
        self.send_unsized(chunkcap_body(b"EXACT", MAXCLOSE_LIMIT), CHUNKCAP_HTML)

    def route_maxclose_over(self):
        body = chunkcap_body(b"OVER", MAXCLOSE_LIMIT * 3 // 2)
        self.send_unsized(body, self.maxclose_type())

    # Over the html limit, under the larger non-html one.
    def route_maxclose_mid(self):
        body = chunkcap_body(b"MID", MAXCLOSE_LIMIT * 9 // 8)
        self.send_unsized(body, CHUNKCAP_BIN)

    # Never closes: only a cut while it is received ends it before -T.
    def route_maxclose_held(self):
        body = chunkcap_body(b"HELD", MAXCLOSE_LIMIT * 2)
        self.send_unsized(body, self.maxclose_type(), hold=True)

    # The same with chunks, never sending the last one.
    def route_maxclose_heldchunked(self):
        body = chunkcap_body(b"HELD", MAXCLOSE_LIMIT * 2)
        self.send_chunked_pieces(body, CHUNKCAP_BIN, hold=True)

    # A redirect with no length: a size rule must not refuse it.
    def route_maxclose_moved(self):
        self.send_unsized(b"moved", CHUNKCAP_HTML, status=302, location="under.bin")

    # Redirects with a body that a size rule or -m would refuse in a 200.
    def route_maxclose_moved_sized(self):
        loc = (("Location", "under.bin"),)
        self.send_raw(b"moved", CHUNKCAP_HTML, loc, status=302)

    def route_maxclose_moved_big(self):
        body = chunkcap_body(b"MOVED", MAXCLOSE_LIMIT * 3 // 2)
        if self.path.endswith("bigclose.html"):
            self.send_unsized(body, CHUNKCAP_HTML, status=302, location="under.bin")
        elif self.path.endswith("bigchunked.html"):
            self.send_chunked_pieces(
                body, CHUNKCAP_HTML, piece=65536, status=302, location="under.bin"
            )
        else:
            self.send_raw(body, CHUNKCAP_HTML, (("Location", "under.bin"),), status=302)

    # Non-200 bodies over -m: a 201 and a 404.
    def route_maxclose_status_big(self):
        status = 201 if self.path.endswith(".bin") else 404
        body = chunkcap_body(b"STATUS", MAXCLOSE_LIMIT * 3 // 2)
        self.send_raw(body, self.maxclose_type(), status=status)

    # A short 200, then a 206 tail under -m that completes a file over it.
    def route_maxclose_resume(self):
        body = chunkcap_body(b"RESUME", MAXCLOSE_LIMIT * 3 // 2)
        m = re.match(r"bytes=(\d+)-", self.headers.get("Range", "") or "")
        if m is None:
            self.send_response(200)
            self.send_header("Content-Type", CHUNKCAP_BIN)
            self.send_header("Content-Length", str(MAXCLOSE_LIMIT // 2 + 1000))
            self.send_header("Accept-Ranges", "bytes")
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(body[: MAXCLOSE_LIMIT // 2])
            self.close_connection = True
            return
        start = int(m.group(1))
        tail = body[start:]
        self.send_response(206)
        self.send_header("Content-Type", CHUNKCAP_BIN)
        crange = "bytes %d-%d/%d" % (start, len(body) - 1, len(body))
        self.send_header("Content-Range", crange)
        self.send_header("Content-Length", str(len(tail)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(tail)

    # On update, an unrequested 206 whose Content-Range total understates its
    # Content-Length, which -m refuses.
    def route_maxclose_understated(self):
        if self.refetch_pass() == 1:
            self.send_raw(b"KEPT-COPY" + b"k" * 491, CHUNKCAP_BIN)
            return
        body = b"u" * (MAXCLOSE_LIMIT * 3 // 2)
        self.send_response(206)
        self.send_header("Content-Type", CHUNKCAP_BIN)
        self.send_header("Content-Range", "bytes 0-499/500")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            try:
                self.wfile.write(body)
            except OSError:
                pass

    # Control: this page passes the ceiling under a Content-Length.
    def route_maxclose_sized(self):
        self.send_raw(chunkcap_body(b"SIZED", MAXCLOSE_LIMIT * 3 // 2), CHUNKCAP_HTML)

    # Pages past the in-memory limit that 3027 lowers to OVERSIZE_LIMIT: each
    # links to a page that only a parse would find.
    def route_oversize_index(self):
        self.send_html(
            '\t<a href="sized.html">sized</a>\n'
            '\t<a href="sized.css">css</a>\n'
            '\t<a href="chunked.html">chunked</a>\n'
            '\t<a href="close.html">close</a>\n'
            '\t<a href="small.html">small</a>\n'
            '\t<a href="missing.html">missing</a>\n'
            '\t<a href="pic.jpg">contested</a>\n'
            '\t<a href="gzip.html">gzip</a>\n'
            '\t<a href="cut.html">cut</a>\n'
            '\t<a href="cutupd.html">cut on update</a>\n'
        )

    oversize_cutupd_seen = 0

    def route_oversize_page(self, path):
        name = path.rsplit("/", 1)[-1].split(".")[0]
        lastmod = (("Last-Modified", BIG_LASTMOD),)
        if name == "cutupd":
            Handler.oversize_cutupd_seen += 1
        if name == "sized" and self.headers.get("If-Modified-Since"):
            self.send_response(304)
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif path.endswith(".bin"):
            # a cut file never spilled, so it stays
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", "200000")
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(b"x" * 100000)
            self.close_connection = True
        elif name in ("rst", "hold"):
            # half a spilled page, then a reset (rst) or a stall the client ends
            body = oversize_body(b"OVERSIZE-" + name.upper().encode())
            self.send_response(200)
            self.send_header("Content-Type", CHUNKCAP_HTML)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body[: len(body) // 2])
            self.wfile.flush()
            if name == "hold":
                self.connection.settimeout(30)
                try:
                    while self.connection.recv(4096):
                        pass
                except OSError:
                    pass
            else:
                time.sleep(0.3)  # let the client read past the limit first
                self.connection.setsockopt(
                    socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0)
                )
                self.connection.close()
            self.close_connection = True
        elif path.endswith(".css"):
            body = oversize_body(
                b"/* OVERSIZE-SIZED-CSS */ @import url(hidden-css.css);"
            )
            self.send_raw(body, "text/css", lastmod)
        elif name == "sized":
            self.send_raw(oversize_body(b"OVERSIZE-SIZED"), CHUNKCAP_HTML, lastmod)
        elif name == "gzip":
            # small on the wire, past the limit once decoded
            body = gzip.compress(oversize_body(b"OVERSIZE-GZIP"))
            self.send_raw(body, CHUNKCAP_HTML, (("Content-Encoding", "gzip"),))
        elif name == "pic":
            # a contested extension, whose slot stays locked for the type sniff
            self.send_raw(oversize_body(b"OVERSIZE-PIC"), CHUNKCAP_HTML)
        elif name == "chunked":
            self.send_chunked_pieces(
                oversize_body(b"OVERSIZE-CHUNKED"), CHUNKCAP_HTML, piece=8192
            )
        elif name == "close":
            # no Content-Length: the close ends the body
            self.send_response(200)
            self.send_header("Content-Type", CHUNKCAP_HTML)
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(oversize_body(b"OVERSIZE-CLOSE"))
            self.close_connection = True
        elif name == "cut" or (name == "cutupd" and Handler.oversize_cutupd_seen > 1):
            # half the announced body, then close (cutupd after its 1st fetch)
            body = oversize_body(b"OVERSIZE-CUT")
            self.send_response(200)
            self.send_header("Content-Type", CHUNKCAP_HTML)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(body[: len(body) // 2])
            self.close_connection = True
        elif name == "cutupd":
            body = oversize_body(b"OVERSIZE-CUTUPD")
            self.send_raw(body, CHUNKCAP_HTML, lastmod)
        elif name == "missing":
            # an error page is never saved to disk, so the refusal stands
            body = oversize_body(b"OVERSIZE-MISSING")
            self.send_response(404)
            self.send_header("Content-Type", CHUNKCAP_HTML)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif name == "small":
            self.send_html('<p>OVERSIZE-SMALL</p><a href="small-found.html">x</a>')
        else:
            self.send_html("<p>OVERSIZE-%s</p>" % name.upper())

    # Aborts the chunked body with an RST, so the read fails rather than seeing a
    # clean EOF and the transfer is already in error before the framing check.
    def route_chunktrunc_reset(self):
        self.protocol_version = "HTTP/1.1"
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command == "HEAD":
            return
        try:
            body = b"CHUNKRESET\n" + b"\x31\x32\x33\xcd" * 4096
            self.wfile.write(b"%X\r\n" % len(body) + body + b"\r\n")
            self.wfile.flush()
            time.sleep(0.5)  # let the client consume the chunk first
            self.connection.setsockopt(
                socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0)
            )
            self.connection.close()
        except OSError:
            pass
        self.close_connection = True

    # Content-Disposition naming: the attachment filename replaces the
    # URL-derived name; path components in it are stripped (RFC 2616).
    CDISPO_NAMES = {
        "/cdispo/fetch.php": "report.pdf",
        "/cdispo/evil.php": "../../evil.pdf",
    }

    def route_cdispo_index(self):
        self.send_html(
            '\t<a href="fetch.php">report</a>\n' '\t<a href="evil.php">evil</a>\n'
        )

    def route_cdispo(self):
        filename = self.CDISPO_NAMES[urlsplit(self.path).path]
        cdispo = 'attachment; filename="%s"' % filename
        self.send_raw(
            self.FAKE_PDF,
            "application/pdf",
            extra_headers=[("Content-Disposition", cdispo)],
        )

    # Content-Disposition beside a Content-Type, under URLs that look like a
    # page: a script or style sheet keeps its type, and a page named as a
    # spreadsheet is not parsed. Each .bin is a never-scanned reference.
    CDTYPE_SCRIPT = b'var c = [{"text": "see <img srcset=\\"}];alert(1)//"}];\n'
    CDTYPE_LINKED = b'var page = "fromscript.html";\n'
    CDTYPE_SHEET = b"body { background: url(bg.png); }\n"
    CDTYPE_EXPORT = b'<html><body><a href="unseen.html">x</a></body></html>\n'
    CDTYPE_NAMED = b'<html><body><a href="seen.html">x</a></body></html>\n'
    CDTYPE_SVG = b'<svg xmlns="http://www.w3.org/2000/svg"><a href="%s">x</a></svg>\n'
    # last URL component: body, Content-Type, Content-Disposition file name
    CDTYPE_FILES = {
        "comments.htm": (CDTYPE_SCRIPT, "text/javascript", "comments.js"),
        "comments.bin": (CDTYPE_SCRIPT, "application/octet-stream", None),
        "noext": (CDTYPE_LINKED, "text/javascript", "noext.js"),
        "sheet.html": (CDTYPE_SHEET, "text/css", "sheet.css"),
        "bg.png": (FAKE_PNG, "image/png", None),
        "export.htm": (CDTYPE_EXPORT, "text/html", "export.xls"),
        "export.bin": (CDTYPE_EXPORT, "application/octet-stream", None),
        "named.htm": (CDTYPE_NAMED, "text/html", "named.html"),
        "pic.svg": (CDTYPE_SVG % b"svgunseen.html", "image/svg+xml", "pic.jpg"),
        "pic.bin": (CDTYPE_SVG % b"svgunseen.html", "application/octet-stream", None),
        "plain.svg": (CDTYPE_SVG % b"svgseen.html", "image/svg+xml", None),
    }

    def route_cdtype_index(self):
        self.send_html(
            '\t<script src="comments.htm"></script>\n'
            '\t<a href="comments.bin">reference copy</a>\n'
            '\t<script src="noext"></script>\n'
            '\t<link rel="stylesheet" href="sheet.html" />\n'
            '\t<a href="export.htm">export</a>\n'
            '\t<a href="export.bin">reference copy</a>\n'
            '\t<a href="named.htm">named</a>\n'
            '\t<img src="pic.svg" />\n'
            '\t<a href="pic.bin">reference copy</a>\n'
            '\t<img src="plain.svg" />\n'
        )

    def route_cdtype(self):
        body, ctype, filename = self.CDTYPE_FILES[self.path.rsplit("/", 1)[1]]
        extra = []
        if filename is not None:
            extra.append(("Content-Disposition", 'inline; filename="%s"' % filename))
        self.send_raw(body, ctype, extra_headers=extra)

    def route_cdtype_target(self):
        self.send_html("\tTarget %s reached.\n" % self.path)

    # 302 whose Location carries a #fragment (#204): the fragment is a UA anchor
    # that must be dropped before the target is fetched. A leaked '#' reaches the
    # strict-server guard below and 400s.
    def route_redir_index(self):
        self.send_html(
            '\t<a href="go.php">go</a> <a href="amp.html">amp</a>'
            ' <a href="ent.html">ent</a> <a href="quote.html">quote</a>'
        )

    def route_redir_go(self):
        self.send_response(302, "Found")
        self.send_header("Location", "target.html#section")
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_redir_target(self):
        self.send_raw(b"<html><body>redirect target</body></html>\n", "text/html")

    # Each .html 302s to a target that 404s unless fetched with this exact query.
    AMP = {
        "/redir/amp.html": ("amptarget.php?a=1&b=2#sec", "a=1&b=2"),
        "/redir/ent.html": ("enttarget.php?a=1&amp;b=2", "a=1&amp;b=2"),
        "/redir/quote.html": ("quotetarget.php?a=\"><b>'x y", "a=%22><b>'x%20y"),
    }

    def route_redir_amp(self):
        self.send_response(302, "Found")
        self.send_header("Location", self.AMP[urlsplit(self.path).path][0])
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_redir_amptarget(self):
        src = "/redir/%s.html" % urlsplit(self.path).path[7:-10]
        if urlsplit(self.path).query != self.AMP[src][1]:
            self.send_error(404)
            return
        self.send_raw(b"<html><body>amp target</body></html>\n", "text/html")

    # Redirects to static files under --root: a two-hop chain (301 then
    # 302), an image, a page, and an absolute Location.
    HOPS = {
        "r1": (301, "/hops/r2"),
        "r2": (302, "/hops/final.html"),
        "pic.gif": (302, "/hops/real.gif"),
        "old.html": (301, "/hops/final.html"),
        "abs.html": (302, "http://{host}/hops/final.html"),
        "self.html": (302, "self.html"),
        # out of its folder, for a login typed for /hops/ (test 3200)
        "up.html": (302, "/top.html"),
        # localhost is a second host name of this server. Extensionless names
        # make an add_url probe their type, and so follow the redirect.
        "tolocal.html": (302, "http://localhost:{port}/hops/lhtarget.html"),
        "tolocalmap": (302, "http://localhost:{port}/sitemap.xml/x"),
        "tolocalmap2": (302, "/hops/tolocalmap"),
        # These go to the same server under another name. -%N0 probes the .php one.
        "tolocalnobots.html": (302, "http://localhost:{port}/nobots/moved.html"),
        "tolocalok.html": (302, "http://localhost:{port}/lh/moved.html"),
        "tolocal.php": (302, "http://localhost:{port}/nobots/probed.html"),
        # -%N0 probes these refused .php targets unless it knows not to.
        "tolocal2.php": (302, "http://localhost:{port}/nobots/probed.php"),
        "tonobots.php": (302, "/nobots/same.php"),
        "toblocked.php": (302, "/blocked/f.php"),
        # Another server, named by HOPS_AWAY_PORT (test 2830).
        "away.php": (302, "http://127.0.0.1:{away}/secret/x.html"),
        # A host name HTTRACK_DEBUG_RESOLVE pins to a private address (2835).
        "toprivate": (302, "http://private.test:{away}/p/probed.html"),
        "toprivate.html": (302, "http://private.test:{away}/p/moved.html"),
    }

    def route_hops(self):
        code, location = self.HOPS[urlsplit(self.path).path[len("/hops/") :]]
        self.send_response(code)
        port = self.server.server_address[1]
        self.send_header(
            "Location",
            location.format(
                host=self.headers["Host"],
                port=port,
                away=os.environ.get("HOPS_AWAY_PORT", ""),
            ),
        )
        self.send_header("Content-Length", "0")
        self.end_headers()

    # /NOBOTS/x moves to /nobots/x, which robots.txt forbids (2838).
    def route_nobots_upper(self):
        self.send_response(301)
        self.send_header("Location", urlsplit(self.path).path.lower())
        self.send_header("Content-Length", "0")
        self.end_headers()

    # A reason phrase that reads as the engine's own refusal (2835).
    def route_hops_spoof(self):
        self.send_html(
            "", status=404, extra_status="Refused: the server's address is private"
        )

    # A page on the first fetch, then a 301 into the r2 chain.
    def route_hops_turn(self):
        if self.refetch_pass() == 1:
            self.send_html('\t<a href="final.html">final</a>\n')
            return
        self.send_response(301)
        self.send_header("Location", "/hops/r2")
        self.send_header("Content-Length", "0")
        self.end_headers()

    # A 301 whose body alone passes a small -M.
    def route_hops_heavy(self):
        body = b"x" * 30000
        self.send_response(301)
        self.send_header("Location", "/hops/final.html")
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    # Links and redirects to a local file (FILELINK_CANARY, an absolute POSIX
    # path) in every spelling the parser decodes: none may be followed.
    def route_filelink(self):
        name = urlsplit(self.path).path[len("/filelink/") :]
        canary = os.environ.get("FILELINK_CANARY", "/nonexistent")
        bs = canary.replace("/", "\\")
        if name == "index.html":
            links = [
                "file://" + canary,
                "FILE://" + canary,
                "http://file://" + canary,
                "//file://" + canary,
                "http://fil&#101;://" + canary,
                "http://%66ile://" + canary,
                "file:\\\\" + bs,
                "http:\\\\file:\\\\" + bs,
                "redir1.gif",
                "redir2.gif",
            ]
            body = "".join('<img src="%s"><a href="%s">x</a>\n' % (u, u) for u in links)
            body += '<link rel="stylesheet" href="style.css"><img src="ok.gif">\n'
            self.send_html(body)
        elif name == "style.css":
            css = "a { background: url(file://%s) }\n" % canary
            self.send_raw(css.encode(), "text/css")
        elif name in ("redir1.gif", "redir2.gif"):
            self.send_response(302, "Found")
            prefix = "file://" if name == "redir1.gif" else "http://file://"
            self.send_header("Location", prefix + canary)
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif name == "ok.gif":
            self.send_raw(b"GIF89a filelink-ok", "image/gif")
        else:
            self.send_error(404)

    # Same-host links that -K3 would write as a path a browser reads as the
    # host away.invalid. The redirects add a backslash and a raw TAB, and the
    # last links are controls.
    ROOTURI_PAGE = r"""<script src="SITE//away.invalid/widget.js"></script>
<script src="SITE/\away.invalid/backslash.js"></script>
<a href="SITE///away.invalid/page.html">page</a>
<a href="rooturi-go.php">moved</a>
<a href="rooturi-tab.php">tabbed</a>
<style>
body { background: url(SITE//away.invalid/back.gif); }
div { background: url(SITE/\\away.invalid/escaped.gif); }
</style>
<script>
var escaped = "SITE/\x2faway.invalid/escaped.js";
document.write("<a href=\"SITE/\">home</a>");
document.write('<a href=\'SITE/\'>q</a>');
</script>
<script src="/rooturi-clock.js"></script>
<a href="SITE/">home</a>
"""

    def route_rooturi_index(self):
        site = "http://127.0.0.1:%d" % self.server.server_address[1]
        self.send_html(self.ROOTURI_PAGE.replace("SITE", site))

    def route_rooturi_go(self):
        self.send_redirect("/\\away.invalid/moved.html")

    def route_rooturi_tab(self):
        self.send_redirect("/\t/away.invalid/tabbed.html")

    # A Location past the header-line read buffer (#1291): the engine only ever
    # sees a cut value, so it must drop the header rather than follow a target
    # this server never named.
    def route_longloc_index(self):
        self.send_html('\t<a href="go.php">go</a>')

    def route_longloc_go(self):
        # The target is absolute, because a relative one is capped earlier.
        base = "http://127.0.0.1:%d/longloc/" % self.server.server_address[1]
        self.send_response(302, "Found")
        self.send_header("Location", base + "target.html?q=" + "a" * 2400)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_longloc_target(self):
        self.send_raw(b"<html><body>long-location target</body></html>\n", "text/html")

    # A Location whose cid: form under -%M outgrows the redirect's own buffer:
    # escape_in_url triples each '&'.
    def route_cidloc_index(self):
        self.send_html('\t<a href="go.html">go</a>')

    def route_cidloc_go(self):
        base = "http://127.0.0.1:%d/cidloc/" % self.server.server_address[1]
        self.send_response(301, "Moved Permanently")
        self.send_header("Location", base + "target.html?q=" + "&" * 1100)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_cidloc_target(self):
        self.send_html("cid target")

    # Each "con" folder is saved as "con_", so the -K5 link outgrows the URL.
    PROXYLOC_TARGET = "/proxyloc/" + "con/" * 150 + "page.php"

    def route_proxyloc_index(self):
        self.send_html('\t<a href="go.php">go</a>')

    def route_proxyloc_go(self):
        base = "http://127.0.0.1:%d" % self.server.server_address[1]
        self.send_response(302, "Found")
        self.send_header(
            "Location", base + self.PROXYLOC_TARGET + "?q=" + "a" * 1286 + "&b=1"
        )
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_proxyloc_target(self):
        self.send_html("proxy url target")

    # Serves a quoted CSS url() whose file name holds "(2)".
    def route_cssparen_index(self):
        self.send_html(
            "<style>body { background: url('bg (2).png'); }\n"
            'p { background: url("tile (3).png"); }</style>\n'
            '<div style="background: url(&quot;ent (4).png&quot;)">a</div>\n'
            '<div style="background: url(&#39;apos.png?a=1&amp;b=2&#39;)">b</div>\n'
            '<div style="background: url(&quot;it&#39;s.png&quot;)">c</div>'
        )

    def route_cssparen_png(self):
        self.send_raw(b"\x89PNG\r\n\x1a\n", "image/png")

    # A RealAudio list over 8 KB.
    def route_bigm3u_index(self):
        self.send_html('<a href="list.ram">playlist</a>')

    def route_bigm3u_list(self):
        body = b"\n" * 9000 + b"song.mp3\n"
        self.send_raw(body, "audio/x-pn-realaudio")

    # The same list with a NUL in its head, so htsback leaves it on disk.
    def route_bigm3u_zero(self):
        body = b"\0" + b"\n" * 9000 + b"song.mp3\n"
        self.send_raw(body, "audio/x-pn-realaudio")

    def route_bigm3u_song(self):
        self.send_raw(b"ID3", "audio/mpeg")

    # A RealMedia clip over 8 KB, and its bytes under a type nothing parses.
    BINRAM_BODY = b".RMF\x00\x00\x00\x12" + bytes(range(256)) * 64

    def route_binram_index(self):
        self.send_html('<a href="clip.ra">clip</a> <a href="clip.bin">copy</a>')

    def route_binram_clip(self):
        self.send_raw(self.BINRAM_BODY, "audio/x-pn-realaudio")

    def route_binram_copy(self):
        self.send_raw(self.BINRAM_BODY, "application/octet-stream")

    # Media lists and a clip that carry a Last-Modified time.
    LMRAM = (("Last-Modified", BIG_LASTMOD),)

    def route_lmram_index(self):
        self.send_html('<a href="clip.ra">clip</a> <a href="list.ram">list</a>')

    def route_lmram_clip(self):
        body = b".RMF\x00\x00\x00\x12" + bytes(range(256)) * 8
        self.send_raw(body, "audio/x-pn-realaudio", self.LMRAM)

    def route_lmram_list(self):
        self.send_raw(b"song.mp3\n", "audio/x-pn-realaudio", self.LMRAM)

    def route_lmram_empty(self):
        self.send_raw(b"", "audio/x-pn-realaudio", self.LMRAM)

    # A UTF-16 list over 8 KB, whose link is saved under another name.
    LMRAM_WIDE = b"\xff\xfe" + ("\n" * 9000 + "wide.cgi\n").encode("utf-16-le")

    def route_lmram_wide(self):
        self.send_raw(self.LMRAM_WIDE, "audio/x-pn-realaudio")

    def route_lmram_rwide(self):
        self.send_ranged(self.LMRAM_WIDE, "audio/x-pn-realaudio")

    def route_lmram_rlist(self):
        self.send_ranged(self.LMRAM_WIDE, "audio/x-mpegurl")

    LMRAM_BIG_RM = b".RMF\x00\x00\x00\x12" + bytes(range(256)) * 200

    def route_lmram_big_rm(self):
        self.send_ranged(self.LMRAM_BIG_RM, "audio/x-pn-realaudio")

    def route_lmram_page(self):
        self.send_ranged(b"<html><body>" + b"x" * 9000 + b"</body></html>", "text/html")

    def route_lmram_notes(self):
        self.send_ranged(b"plain text line\n" * 600, "text/plain")

    # One playlist per m3u content type and line ending, each naming its own songs.
    PLAYLIST_MIMES = {
        "xmpegurl.m3u": ("audio/x-mpegurl", b"\n"),
        "mpegurl.m3u": ("audio/mpegurl", b"\n"),
        "appxmpegurl.m3u": ("application/x-mpegurl", b"\n"),
        "hls.m3u8": ("application/vnd.apple.mpegurl", b"\n"),
        "crlf.m3u": ("audio/x-mpegurl", b"\r\n"),
        "cr.m3u": ("audio/x-mpegurl", b"\r"),
        "ram.ram": ("audio/x-pn-realaudio", b"\r\n"),
        "octet.m3u8": ("application/octet-stream", b"\n"),
    }

    # Playlists sent verbatim, for the shapes the fixed line list cannot take.
    PLAYLIST_RAW = {
        "noeolcr.m3u": (
            "audio/x-mpegurl",
            b"#EXTM3U\r#c4.cgi\rnoeolcr.cgi\rnoeolcr2.cgi",
        ),
        "noeollf.m3u": ("audio/x-mpegurl", b"#EXTM3U\nnoeollf.cgi\nnoeollf2.cgi"),
        "bom.m3u": ("audio/x-mpegurl", b"\xef\xbb\xbf#EXTM3U\nbom.cgi\n"),
        "twotok.m3u": ("audio/x-mpegurl", b"twotok.cgi twotok2.cgi\n"),
        "octet.bin": ("application/octet-stream", b"octetbin.cgi\n"),
        # 2 MiB of blanks: hangs a parser that rescans them per byte
        "blankrun.m3u": (
            "audio/x-mpegurl",
            b"#EXTM3U\n" + b" \t" * (1 << 20) + b"blankrun.cgi\n",
        ),
        "blankram.ram": (
            "audio/x-pn-realaudio",
            b" \t" * (1 << 20) + b"blankram.cgi\n",
        ),
    }

    def route_playlistmime(self):
        name = self.path.split("?")[0].rsplit("/", 1)[-1]
        if name == "index.html":
            names = list(self.PLAYLIST_MIMES) + list(self.PLAYLIST_RAW)
            self.send_html("".join('<a href="%s">p</a>\n' % n for n in names))
        elif name in self.PLAYLIST_RAW:
            mime, body = self.PLAYLIST_RAW[name]
            self.send_raw(body, mime)
        elif name in self.PLAYLIST_MIMES:
            mime, eol = self.PLAYLIST_MIMES[name]
            song = name.split(".")[0].encode()
            lines = [b"#EXTM3U", b"#EXTINF:1,x #y", song + b".cgi", b"#EXT-X-FOO:BAR=1"]
            lines += [b"", b'#EXT-X-KEY:METHOD=AES-128,URI="key.bin"', b"  ", b"#c.cgi"]
            lines += [song + b"2.cgi?a#b", b"  " + song + b"3.cgi", b"\t#t.cgi"]
            lines += [b"#EXT-X-ENDLIST"]
            self.send_raw(eol.join(lines) + eol, mime)
        elif name.endswith(".cgi"):
            self.route_bigm3u_song()
        else:
            self.send_error(404)

    # Link lists holding NULs, typed or left to the extension guess.
    NULLIST = {
        "map.aam": ("application/x-authorware-map", b"hdr\0seg1.html\0\0seg2.html\0"),
        "guess.aam": ("application/octet-stream", b"hdr\0seg3.html\0"),
        "typed.m3u": ("audio/x-mpegurl", b"#EXTM3U\nsonga.cgi\0\n"),
        "guess.m3u": ("application/octet-stream", b"#EXTM3U\nsongb.cgi\0\n"),
    }

    def route_nullist(self):
        name = self.path.split("?")[0].rsplit("/", 1)[-1]
        if name == "index.html":
            self.send_html("".join('<a href="%s">l</a>\n' % n for n in self.NULLIST))
        elif name in self.NULLIST:
            mime, body = self.NULLIST[name]
            self.send_raw(body, mime)
        elif name in ("seg1.html", "seg2.html", "seg3.html"):
            self.send_html("segment")
        elif name in ("songa.cgi", "songb.cgi"):
            self.route_bigm3u_song()
        else:
            self.send_error(404)

    # a long header httrack never parses, like the one algolia.com sends
    LONGCSP = ("Content-Security-Policy-Report-Only", "script-src " + "a" * 4800)

    def route_longcsp_index(self):
        self.send_raw(
            b'<html><body><a href="page.html">page</a></body></html>\n',
            "text/html",
            (self.LONGCSP,),
        )

    def route_longcsp_page(self):
        self.send_raw(b"<html><body>page</body></html>\n", "text/html", (self.LONGCSP,))

    # same shape with a Location the reader takes whole: the control proving
    # the fixture only refuses because the header outran the read
    def route_shortloc_index(self):
        self.send_html('\t<a href="go.php">go</a>')

    def route_shortloc_go(self):
        base = "http://127.0.0.1:%d/shortloc/" % self.server.server_address[1]
        self.send_response(302, "Found")
        self.send_header("Location", base + "target.html?q=" + "a" * 40)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_shortloc_target(self):
        self.send_raw(b"<html><body>short-location target</body></html>\n", "text/html")

    # --- /mini304/: tiny fully-cacheable site (an update gets only 304s) ---
    def route_mini304_index(self):
        self.big_send(
            b'<html><body>\n\t<a href="page.html">page</a>\n</body></html>\n',
            "text/html",
        )

    def route_mini304_page(self):
        self.big_send(b"<html><body>tiny cacheable page</body></html>\n", "text/html")

    # --- /nswap/: an --update -N change makes kept PDFs trade names (#2809)
    NSWAP_PAGES = {
        "/nswap/swap.html": ("p?a=1&b=2", "p?a=2&b=1"),
        "/nswap/chain.html": ("p?a=1&b=2", "p?a=2&b=3", "p?a=3&b=4"),
        "/nswap/dir.html": ("p?a=1&b=2",),
        "/nswap/late.html": ("late2.html", "p?a=1&b=3"),
        "/nswap/late2.html": ("p?a=2&b=1",),
        "/nswap/stray.html": ("p?a=1&b=2",),
    }

    def route_nswap_page(self):
        links = "".join(
            '<a href="%s">p</a>\n' % href.replace("&", "&amp;")
            for href in self.NSWAP_PAGES[urlsplit(self.path).path]
        )
        self.big_send(
            ("<html><body>\n%s</body></html>\n" % links).encode(), "text/html"
        )

    def route_nswap_p(self):
        query = urlsplit(self.path).query
        # hold this 304 until late2.html has named its partner
        if self.headers.get("If-Modified-Since"):
            sys.stderr.write("NSWAP-COND %s\n" % query)
            sys.stderr.flush()
            if query == "a=1&b=3":
                time.sleep(2)
        else:
            sys.stderr.write("NSWAP-FULL %s\n" % query)
            sys.stderr.flush()
        self.big_send(b"%PDF-1.4\nnswap " + query.encode() + b"\n", "application/pdf")

    # --- /jsredir/: redirects to a Location that is not an address, whose
    # moved page must lead to the live URL and not to the Location ---
    JSREDIR_TARGETS = {
        "/jsredir/js/": "JavaScript:alert(1)",
        "/jsredir/vb/": "vbscript:alert(1)",
        "/jsredir/data/": "data:text/html,<script>alert(1)</script>",
        "/jsredir/mail/": "MAILTO:alert(1)@example.com",
        "/jsredir/page/": "../target.html",
        "/jsredir/file/": "file:///etc/passwd",
        "/jsredir/foo/": "foo:bar",
        "/jsredir/empty/": "",
        "/jsredir/long/": "http://example.com/" + "a" * 4096,
        "/jsredir/login/": "javascript:alert(1)",
    }

    def route_jsredir_index(self):
        links = ["js/", "vb/", "data/", "mail/", "page/", "late.html"]
        links += ["file/", "foo/", "empty/", "long/"]
        links.append("http://u:pw@%s/jsredir/login/" % self.headers["Host"])
        self.send_html("".join('<a href="%s">go</a>\n' % link for link in links))

    def route_jsredir_go(self):
        self.send_response(302, "Found")
        self.send_header("Location", self.JSREDIR_TARGETS[urlsplit(self.path).path])
        self.send_header("Content-Length", "0")
        self.end_headers()

    # A page on the first crawl, then a redirect to javascript: on --update.
    def route_jsredir_late(self):
        seen = Handler.REFETCH_SEEN.get(self.path, 0)
        if self.command != "HEAD":
            Handler.REFETCH_SEEN[self.path] = seen + 1
        if seen == 0:
            self.send_html("jsredir late")
        else:
            self.send_response(302, "Found")
            self.send_header("Location", "javascript:alert(1)")
            self.send_header("Content-Length", "0")
            self.end_headers()

    def route_jsredir_target(self):
        self.send_html("jsredir target")

    # --- /mime304/: a -mime: filter must hold when the server answers 304 ---
    def route_mime304_index(self):
        self.big_send(
            b'<html><body>\n\t<a href="pic.gif">pic</a>\n'
            b'\t<a href="page.html">page</a>\n</body></html>\n',
            "text/html",
        )

    def route_mime304_pic(self):
        self.big_send(b"GIF89a" + b"\x00" * 64, "image/gif")

    def route_mime304_page(self):
        self.big_send(b"<html><body>mime304 page</body></html>\n", "text/html")

    # --- /mimechg/: chg.php is text/html on the first fetch, image/gif after
    def route_mimechg_index(self):
        self.big_send(
            b'<html><body><a href="chg.php">chg</a>'
            b' <a href="chg.php?a=1&amp;b=2">q</a></body></html>\n',
            "text/html",
        )

    def route_mimechg_chg(self):
        seen = Handler.REFETCH_SEEN.get(self.path, 0)
        if self.command != "HEAD":
            Handler.REFETCH_SEEN[self.path] = seen + 1
        if seen == 0:
            self.big_send(b"<html><body>chg</body></html>\n", "text/html")
        else:
            self.send_raw(b"GIF89a" + b"\x00" * 64, "image/gif")

    # --- /mimegif/: pic.php is always image/gif
    def route_mimegif_index(self):
        self.big_send(
            b'<html><body><a href="pic.php">pic</a></body></html>\n', "text/html"
        )

    def route_mimegif_pic(self):
        self.send_raw(b"GIF89a" + b"\x00" * 64, "image/gif")

    # --- /mimeimg/: x.png, s.js and d.pdf turn image/gif after the first fetch
    def route_mimeimg_index(self):
        self.big_send(
            b'<html><body><img src="x.png"><script src="s.js"></script>'
            b'<a href="d.pdf">d</a></body></html>\n',
            "text/html",
        )

    def route_mimeimg_file(self):
        seen = Handler.REFETCH_SEEN.get(self.path, 0)
        if self.command != "HEAD":
            Handler.REFETCH_SEEN[self.path] = seen + 1
        first = {
            "/mimeimg/x.png": (b"\x89PNG\r\n\x1a\n" + b"\x00" * 64, "image/png"),
            "/mimeimg/s.js": (b"var s = 1;\n", "application/javascript"),
            "/mimeimg/d.pdf": (b"%PDF-1.4\n%%EOF\n", "application/pdf"),
        }[self.path]
        if seen == 0:
            self.send_raw(*first)
        else:
            self.send_raw(b"GIF89a" + b"\x00" * 64, "image/gif")

    # --- /bakname/: #774, a mirrored file named like a re-fetch backup ----
    # The update backs up a.bin, which changes every pass. The sibling sits at
    # the backup's exact path and only revalidates, so it must survive.
    BAKNAME_SIB = b"BAKNAME-SIBLING\n" + b"\x41\x42\x43\x44" * 512

    def route_bakname_index(self):
        self.send_html(
            '\t<a href="a.bin">a</a>\n' '\t<a href="hts-tmp/a.bin.bak">bak</a>\n'
        )

    def route_bakname_main(self):
        v = 1 if self.refetch_pass() == 1 else 2
        self.send_raw(
            b"BAKNAME-MAIN-V%d\n" % v + b"\x31\x32\x33\x34" * 512,
            "application/octet-stream",
        )

    def route_bakname_sibling(self):
        if self.headers.get("If-Modified-Since") or self.headers.get("If-None-Match"):
            self.send_response(304)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Last-Modified", BIG_LASTMOD)
        self.send_header("Content-Length", str(len(self.BAKNAME_SIB)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(self.BAKNAME_SIB)

    # --- /tmpspace/: #842, the same collision through "hts-tmp%20", which
    # once escaped nothing and then lost its trailing space.
    def route_tmpspace_index(self):
        self.send_html(
            '\t<a href="a.bin">a</a>\n' '\t<a href="hts-tmp%20/a.bin.bak">bak</a>\n'
        )

    # --- /errmask/: #176, a page that 403s on the update keeps its good copy.
    ERRMASK_GOOD = b"KEEP" + b"." * 1020  # 1024 B distinctive non-HTML body
    ERRMASK_ERR = b"<html><body>error 403</body></html>\n"

    def route_errmask_index(self):
        self.send_html(
            '\t<a href="keep.dat">keep</a>\n\t<a href="empty.dat">empty</a>\n'
        )

    def route_errmask_keep(self):
        # First crawl (no validator) gets the 1024 B body + Last-Modified; the
        # update sends a conditional and gets a 403 error page.
        if self.headers.get("If-Modified-Since") or self.headers.get("If-None-Match"):
            self.send_response(403, "Forbidden")
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(self.ERRMASK_ERR)))
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(self.ERRMASK_ERR)
            return
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Last-Modified", BIG_LASTMOD)
        self.send_header("Content-Length", str(len(self.ERRMASK_GOOD)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(self.ERRMASK_GOOD)

    def route_errmask_empty(self):
        # This empty keep.dat twin must still be digested and archived (#839).
        if self.headers.get("If-Modified-Since") or self.headers.get("If-None-Match"):
            self.send_response(403, "Forbidden")
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(self.ERRMASK_ERR)))
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(self.ERRMASK_ERR)
            return
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Last-Modified", BIG_LASTMOD)
        self.send_header("Content-Length", "0")
        self.end_headers()

    # --- /challenge/: #1732, the note must key on the vendor header alone.
    CHALLENGE_BODY = b"<html><body>Checking your browser</body></html>\n"

    def send_challenge(self, extra=()):
        self.send_response(403, "Forbidden")
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(self.CHALLENGE_BODY)))
        for name, value in extra:
            self.send_header(name, value)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(self.CHALLENGE_BODY)

    def route_challenge_blocked(self):
        # Header name in mixed case: the match is case-insensitive.
        self.send_challenge(
            extra=[("Server", "cloudflare"), ("CF-Mitigated", "challenge")]
        )

    def route_challenge_plain(self):
        self.send_challenge()

    def route_challenge_invalue(self):
        # The token inside another header's value must not match.
        self.send_challenge(extra=[("X-Foo", "cf-mitigated: challenge")])

    def route_challenge_folded(self):
        # Same, on a folded continuation line, which is not a header start.
        self.send_challenge(extra=[("X-Bar", "ok\r\n cf-mitigated: challenge")])

    def route_challenge_ok(self):
        # The header on a 200: nothing was refused, so nothing is said.
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(self.CHALLENGE_BODY)))
        self.send_header("CF-Mitigated", "challenge")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(self.CHALLENGE_BODY)

    # --- /typeprobe/: a -%N0 type probe meets a redirect the filters refuse
    def route_typeprobe_index(self):
        self.send_html('<a href="go.php">go</a> <a href="page.html">page</a>\n')

    def route_typeprobe_go(self):
        self.send_redirect("secret/s.html")

    def route_typeprobe_page(self):
        self.send_raw(b"<html><body>page</body></html>", "text/html")

    # --- delayed-type degenerate paths (issues #5/#107) --------------------
    def route_delayed_index(self):
        self.send_html(
            '\t<a href="noloc.php">noloc</a>\n'
            '\t<a href="selfloop.php">selfloop</a>\n'
            '\t<a href="chain1.php">chain</a>\n'
            '\t<a href="redir.php">redir</a>\n'
            '\t<a href="notype.bin">notype</a>\n'
            '\t<a href="empty.php">empty</a>\n'
            '\t<a href="slow">slow</a>\n'
            '\t<a href="blob">blob</a>\n'
        )

    def send_redirect(self, location):
        self.send_response(302, "Found")
        if location is not None:
            self.send_header("Location", location)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_delayed_noloc(self):
        self.send_redirect(None)  # 302 without Location: name never resolves

    def route_delayed_selfloop(self):
        self.send_redirect("selfloop.php")

    def route_hostalias_moved(self):
        # 301 to another hostname of this site, the case --host-alias is for
        self.send_response(301, "Moved Permanently")
        self.send_header("Location", "http://alias.example.invalid/hostalias/c.html")
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_hostalias_noext(self):
        # no extension, so the type probe re-requests this URL: it must already
        # carry the canonical host by then
        self.send_raw(
            b"<html><body>type known only from the probe</body></html>",
            "text/html",
        )

    def route_hostalias_sitemap(self):
        # the sitemap seeder records a link without naming it first
        self.send_raw(
            '<?xml version="1.0" encoding="UTF-8"?>\n'
            '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">'
            "<url><loc>http://alias.example.invalid/hostalias/e.html</loc></url>"
            "</urlset>\n".encode(),
            "application/xml",
        )

    def route_delayed_chain(self):
        # chain1..chain9: one more hop than the type-check redirect budget
        n = int(urlsplit(self.path).path.rsplit("chain", 1)[1].split(".")[0])
        if n < 9:
            self.send_redirect("chain%d.php" % (n + 1))
        else:
            self.send_raw(self.FAKE_PDF, "application/pdf")

    def route_delayed_redir(self):
        self.send_redirect("real.pdf")

    def route_delayed_realpdf(self):
        self.send_raw(self.FAKE_PDF, "application/pdf")

    def route_delayed_notype(self):
        self.send_raw(self.FAKE_PDF, None)

    def route_delayed_empty(self):
        self.send_raw(b"", "text/html")  # 200 + Content-Length: 0

    # Untyped text whose body comes after its headers: the name must wait for it.
    def route_delayed_slow(self):
        body = b"Names of the contributors\n"
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command == "HEAD":
            return
        self.wfile.flush()
        time.sleep(1)
        self.wfile.write(body)

    # Untyped, no magic, at a bare name: it must keep that name on --update.
    def route_delayed_blob(self):
        self.send_raw(b"\x01\x02\x03" + b"\x00" * 64, None)

    # --- /cookiewall/ (#15): a self-redirect that only sets a cookie is a
    # consent wall; httrack must replay the cookie and fetch the real page.
    WALL_MARK = b"REAL-CONTENT-BEHIND-COOKIE-WALL"

    def route_cookiewall_index(self):
        self.send_html('\t<a href="wall.php">wall</a>')

    def route_cookiewall_wall(self):
        self._cookiewall_reply("wall.php")

    # Known-extension twin: .html so the type is not delayed-resolved.
    def route_cookiewall2_index(self):
        self.send_html('\t<a href="wall.html">wall</a>')

    def route_cookiewall2_wall(self):
        self._cookiewall_reply("wall.html")

    # Secure twin, crawled over TLS: the wall is seen to change only when the
    # engine asks with the https scheme.
    def route_cookiewall5_index(self):
        self.send_html('\t<a href="wall.php">wall</a>')

    def route_cookiewall5_wall(self):
        self._cookiewall_reply("wall.php", "gate=1; Path=/; Secure")

    def _cookiewall_reply(self, location, set_cookie="gate=1; Path=/"):
        if self.request_cookies().get("gate") == "1":
            self.send_raw(
                b"<html><body>" + self.WALL_MARK + b"</body></html>\n", "text/html"
            )
        else:
            self._wall_redirect(location, set_cookie)

    # One URL named many times whose redirect leaves the mirror: each mention
    # is replayed from memory and must not walk the cookie jar.
    COOKIEREPLAY_MENTIONS = 300

    def route_cookiereplay_index(self):
        self.send_html('<img src="a.php">\n' * self.COOKIEREPLAY_MENTIONS)

    def route_cookiereplay_a(self):
        self._wall_redirect("http://127.0.0.2/x.gif", None)

    # No-cookie self-redirect: the jar never changes, so httrack must give up at
    # once rather than re-fetch (proves the cookie-wall retry stays gated on #15).
    def route_cookiewall3_index(self):
        self.send_html('\t<a href="wall.php">wall</a>')

    def route_cookiewall3_wall(self):
        self._wall_redirect("wall.php", None)

    # Ever-changing cookie: every hit sets a fresh value, so the jar keeps
    # changing; httrack must stop at the loops<7 cap, not spin forever.
    def route_cookiewall4_index(self):
        self.send_html('\t<a href="wall.php">wall</a>')

    def route_cookiewall4_wall(self):
        nonce = int(self.request_cookies().get("gate", "0")) + 1
        self._wall_redirect("wall.php", f"gate={nonce}; Path=/")

    # A page that deletes the SID cookie, for the --cookies-file rewrite.
    def route_cookies_forget(self):
        self._set_cookies.append("SID=x; Max-Age=0; Path=/")
        sid = self.request_cookies().get("SID", "none")
        self.send_html(f"\tForgotten SID={sid}.")

    # --- /manycookies/ (#101): the gate page needs every cookie back.
    MANY_COOKIES = 12
    MANY_MARK = b"ALL-COOKIES-REPLAYED"

    def _many_cookies(self):
        return [("c%02d" % i, "v%02d" % i) for i in range(self.MANY_COOKIES)]

    def route_manycookies_index(self):
        for name, value in self._many_cookies():
            self._set_cookies.append(f"{name}={value}; Path=/manycookies/")
        self.send_html('\t<a href="gate.html">gate</a>')

    def route_manycookies_gate(self):
        jar = self.request_cookies()
        missing = [n for n, v in self._many_cookies() if jar.get(n) != v]
        if missing:
            self.fail_cookie("cookie " + ",".join(missing))
            return
        self.send_raw(
            b"<html><body>" + self.MANY_MARK + b"</body></html>\n", "text/html"
        )

    def _wall_redirect(self, location, set_cookie):
        self.send_response(302, "Found")
        self.send_header("Location", location)
        if set_cookie is not None:
            self.send_header("Set-Cookie", set_cookie)
        self.send_header("Content-Length", "0")
        self.end_headers()

    # -E time-limit (#481): pages that trickle far longer than any -E budget,
    # so only an engine-side abort can end the crawl.
    TRICKLE_SECONDS = 60

    def send_bin_index(self):
        """Index page linking p0.bin..p7.bin (shared by trickle and bigfiles)."""
        self.send_html(
            "".join('\t<a href="p%d.bin">p%d</a>\n' % (i, i) for i in range(8))
        )

    def route_trickle_index(self):
        self.send_bin_index()

    # #1109: slow.html outlasts any small -E budget and is the only source of
    # the leaf links, which a stopped parser then drops.
    ABORTPURGE_SECONDS = 5

    def route_abortpurge_index(self):
        self.send_html('\t<a href="slow.html">slow</a>\n')

    def route_abortpurge_slow(self):
        time.sleep(self.ABORTPURGE_SECONDS)
        self.send_html(
            "".join('\t<a href="x%d.html">x%d</a>\n' % (i, i) for i in range(6))
        )

    def route_abortpurge_leaf(self):
        self.send_html("\t<p>leaf</p>\n")

    # #97: a path long enough that the CLI in-progress column truncates it at 80
    # columns but not at 200. Its own index: /trickle/ is asserted on elsewhere.
    def route_deeptrickle_index(self):
        self.send_html('\t<a href="p0.bin">p0</a>\n\t<a href="p1.bin">p1</a>\n')

    def route_trickle_page(self, seconds=None):
        seconds = seconds or self.TRICKLE_SECONDS
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(2 * seconds))
        self.end_headers()
        if self.command == "HEAD":
            return
        try:
            for _ in range(seconds):
                self.wfile.write(b"xy")
                self.wfile.flush()
                time.sleep(1.0)
        except OSError:
            pass

    # #128: holds the socket until SHORT_TRICKLE_RELEASE exists, else for 8s.
    def route_short_trickle(self):
        release = os.environ.get("SHORT_TRICKLE_RELEASE")
        if not release:
            self.route_trickle_page(8)
            return
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", "16")
        self.end_headers()
        if self.command == "HEAD":
            return
        try:
            self.wfile.write(b"xy")
            self.wfile.flush()
            deadline = time.monotonic() + 60
            while not os.path.exists(release) and time.monotonic() < deadline:
                time.sleep(0.05)
            self.wfile.write(b"xy" * 7)
        except OSError:
            pass

    # Holds the headers until the test creates STOPTYPE_RELEASE, so a ^C
    # lands before the engine knows the type.
    def route_stoptype_held(self):
        mark = os.environ.get("STOPTYPE_MARK")
        release = os.environ.get("STOPTYPE_RELEASE", "")
        if mark:
            self.append_log(mark, "%s\n" % self.command)
        deadline = time.monotonic() + 30
        while not os.path.exists(release) and time.monotonic() < deadline:
            time.sleep(0.05)
        # .m3u: a playlist too big and too binary to reload, so it stays on
        # disk while its slot waits for the parser
        kinds = {
            ".html": ("text/html", b"<html>held</html>"),
            ".m3u": ("audio/x-mpegurl", b"\0\xff" * 4500),
        }
        ctype, body = kinds.get(
            os.path.splitext(self.path)[1],
            ("application/octet-stream", b"0123456789abcdef"),
        )
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command == "HEAD":
            return
        try:
            self.wfile.write(body)
        except OSError:
            pass

    # Whole on the first fetch, then a quarter of it over 3 seconds, cut short.
    def route_dripcut_bin(self):
        if self.refetch_pass() == 1:
            self.send_raw(self.DRIPCUT_BODY, "application/octet-stream")
            return
        self.send_dripcut()

    # Whole with a validator, then cut short, then 304 to a conditional request.
    def route_dripcut_again(self):
        n = self.refetch_pass()
        if n == 2:
            self.send_dripcut()
        elif n > 2 and self.headers.get("If-Modified-Since"):
            self.send_response(304)
            self.send_header("Content-Length", "0")
            self.end_headers()
        else:
            self.send_raw(
                self.DRIPCUT_BODY,
                "application/octet-stream",
                extra_headers=[("Last-Modified", BIG_LASTMOD)],
            )

    # A quarter over 3 seconds on every fetch, cut short.
    def route_dripcut_always(self):
        self.send_dripcut()

    DRIPCUT_BODY = b"0123456789abcdef" * 4000

    def send_dripcut(self):
        body = self.DRIPCUT_BODY
        mark = os.environ.get("STOPTYPE_MARK")
        if mark:
            self.append_log(mark, "%s\n" % self.command)
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        try:
            for i in range(0, len(body) // 4, 1000):
                self.wfile.write(body[i : i + 1000])
                self.wfile.flush()
                time.sleep(0.2)
        except OSError:
            pass

    # hts-run.json: s0..s7.bin send 20000 bytes over 6 seconds, so a cap or a
    # stop cuts them mid-body.
    def route_runslow_index(self):
        self.send_html(
            "".join('\t<a href="s%d.bin">s%d</a>\n' % (i, i) for i in range(8))
        )

    def route_runslow_bin(self):
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", "20000")
        self.end_headers()
        if self.command == "HEAD":
            return
        try:
            for _ in range(20):
                self.wfile.write(b"z" * 1000)
                self.wfile.flush()
                time.sleep(0.3)
        except OSError:
            pass

    # A page sent whole on the first fetch, then over 12 seconds, past -E2's
    # grace.
    def route_runslow_page(self):
        body = b"<html><body>" + b"z" * 19973 + b"</body></html>\n"
        if self.refetch_pass() == 1:
            self.send_raw(body, "text/html")
            return
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        try:
            for i in range(0, len(body), 1000):
                self.wfile.write(body[i : i + 1000])
                self.wfile.flush()
                time.sleep(0.6)
        except OSError:
            pass

    # hts-run.json: r.bin cuts every odd answer, so --retries=1 fetches it whole.
    def route_runretry_index(self):
        self.send_html('\t<a href="r.bin">r</a>\n')

    def route_runretry_bin(self):
        body = b"r" * 8000
        if self.refetch_pass() % 2 == 1:
            self.send_truncated(body, "application/octet-stream")
        else:
            self.send_raw(body, "application/octet-stream")

    # hts_cancel_transfer(): a long and a short transfer at once.
    def route_canceltwo_index(self):
        self.send_html(
            '\t<a href="long.bin">long</a>\n\t<a href="short.bin">short</a>\n'
        )

    # A cancel, then a real failure: next.html trickles for 4s, so its link to
    # cut.bin is only fetched after long.bin was cancelled.
    def route_cancelfail_index(self):
        self.send_html(
            '\t<a href="long.bin">long</a>\n\t<a href="next.html">next</a>\n'
        )

    def route_cancelfail_next(self):
        body = PAGE.format(body='\t<a href="cut.bin">cut</a>\n').encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command == "HEAD":
            return
        try:
            for i in range(4):
                self.wfile.write(body[i : i + 1])
                self.wfile.flush()
                time.sleep(1.0)
            self.wfile.write(body[4:])
        except OSError:
            pass

    # The body stops well short of its Content-Length, and the socket closes.
    def route_cancelfail_cut(self):
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", "1000")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(b"cut")
        self.close_connection = True

    # #973: quoting keeps the < and > in the link the progress panel shows.
    XSS_NAME = "p0<img src=x onerror=alert(1)>'quote.bin"
    # Only a directory reaches the name column, which is elided past 40 chars.
    XSS_DIR = "d0<i'>"

    def route_xssjob_index(self):
        self.send_html('\t<a href="%s/%s">job</a>\n' % (self.XSS_DIR, self.XSS_NAME))

    # #483: trickled .bin pages so the -E stop lands in the type waiter's
    # unlock-to-patch window with body bytes pending.
    def route_dcancel_index(self):
        self.send_bin_index()

    def route_dcancel_page(self):
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", "4096")
        self.end_headers()
        if self.command == "HEAD":
            return
        try:
            for _ in range(32):
                self.wfile.write(b"z" * 128)
                self.wfile.flush()
                time.sleep(0.05)
        except OSError:
            pass

    # #483 via -M: an index 60 bytes under -M50000, so p0's headers cross the
    # cap, and its 4096-byte body stays within the 5000-byte grace.
    DCAP_INDEX_BYTES = 50000 - 60

    def route_dcap_index(self):
        self.send_sized_bin_index(self.DCAP_INDEX_BYTES)

    # p0's namer waits on p1's socket, so p1's end moves p0's .delayed mid-body.
    DMOVE_BODY = b"".join(b"%07d\n" % k for k in range(320))
    dmove_other_asked = threading.Event()
    dmove_first_sent = threading.Event()
    dmove_other_done = threading.Event()

    def route_dmove_index(self):
        self.send_sized_bin_index(self.DCAP_INDEX_BYTES, ["p1.txt", "p0.bin"])

    def route_dmove_page(self, cut=False):
        body = self.DMOVE_BODY
        Handler.dmove_other_asked.wait(60)
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        try:
            time.sleep(1.0)  # past the type waiter, which keeps a body in memory
            self.wfile.write(body[:128])
            self.wfile.flush()
            Handler.dmove_first_sent.set()
            Handler.dmove_other_done.wait(60)
            time.sleep(3.0)  # the move must land before the tail, even on qemu
            for i in range(128, len(body) // 2 if cut else len(body), 128):
                self.wfile.write(body[i : i + 128])
                self.wfile.flush()
                time.sleep(0.15)  # several appends after the move
        except OSError:
            pass

    # The same page, dropped halfway.
    def route_dmovecut_page(self):
        self.route_dmove_page(cut=True)

    def route_dmove_other(self):
        Handler.dmove_other_asked.set()
        Handler.dmove_first_sent.wait(60)
        time.sleep(0.5)  # let httrack write p0's first bytes before the move
        self.send_raw(b"o" * 16, "text/plain")
        Handler.dmove_other_done.set()

    # Honors any Range, so a resume onto a foreign placeholder splices its bytes.
    STALEPART_BODY = b"".join(b"%07d\n" % k for k in range(400))

    def route_stalepart_index(self):
        self.send_html('<a href="blob.bin">blob</a>')

    def route_stalepart_blob(self):
        body = self.STALEPART_BODY
        rng = self.headers.get("Range") or ""
        start = (
            int(rng[len("bytes=") :].split("-")[0]) if rng.startswith("bytes=") else 0
        )
        if 0 < start < len(body):
            self.send_response(206, "Partial Content")
            self.send_header(
                "Content-Range", "bytes %d-%d/%d" % (start, len(body) - 1, len(body))
            )
            body = body[start:]
        else:
            self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    # e.jpg is empty, so its name must come from the wire type.
    def route_emptysniff_index(self):
        self.send_html('<img src="e.jpg">\n<img src="f.jpg">\n')

    def route_emptysniff_image(self):
        empty = urlsplit(self.path).path.endswith("/e.jpg")
        self.send_raw(b"" if empty else self.FAKE_JPEG, "image/png")

    # 60 bytes under -M5000, so the cap trips while p0's headers trickle (#1854).
    DHARD_INDEX_BYTES = 5000 - 60

    def route_dhard_index(self):
        self.send_sized_bin_index(self.DHARD_INDEX_BYTES)

    def route_dhard_page(self):
        self.log_request(200)
        try:
            self.wfile.write(
                b"HTTP/1.0 200 OK\r\nContent-Type: application/octet-stream\r\n"
            )
            for i in range(40):
                self.wfile.write(b"X-Pad-%02d: %s\r\n" % (i, b"p" * 64))
                self.wfile.flush()
                time.sleep(0.05)
            self.wfile.write(b"Content-Length: 16\r\n\r\n" + b"z" * 16)
        except OSError:
            pass

    # An HTML page of links (p0.bin..p7.bin by default), padded to exactly total
    # bytes on the wire.
    def send_sized_bin_index(self, total, names=None):
        names = names or ["p%d.bin" % i for i in range(8)]
        links = "".join('<a href="%s">%s</a>\n' % (n, n.split(".")[0]) for n in names)
        pad = 0
        for _ in range(4):  # two corrections settle the Content-Length digits
            body = ("<html><!--%s-->\n%s</html>\n" % ("x" * pad, links)).encode()
            head = (
                "HTTP/1.0 200 OK\r\nContent-Type: text/html\r\n"
                "Content-Length: %d\r\n\r\n" % len(body)
            ).encode()
            missing = total - len(head) - len(body)
            if missing == 0:
                break
            pad += missing
        assert missing == 0, "the index cannot be sized exactly"
        self.log_request(200)
        self.wfile.write(head + body)

    # -M byte cap (#77): large fast files so a crawl overruns -M immediately.
    BIGFILE_BYTES = 640 * 1024

    def route_bigfiles_index(self):
        self.send_bin_index()

    def route_bigfile(self):
        self.send_raw(b"x" * self.BIGFILE_BYTES, "application/octet-stream")

    # p0 answers at once and the rest are slow, so a stop request written after
    # p0's probe lands while p1's probe is in flight (tests 262 and 436).
    SLOWPROBE_SECONDS = 10.0

    def route_slowprobe_page(self):
        # The usual line comes after the reply, too late to count the probes.
        self.log_message("arrived %s %s", self.command, self.path)
        if not self.path.startswith("/slowprobe/p0."):
            time.sleep(self.SLOWPROBE_SECONDS)
        self.send_raw(b"s" * 4096, "application/octet-stream")

    # Every page answers after a pause shorter than --timeout=1 (test 2422).
    LATENCY_SECONDS = 0.25
    LATENCY_PAGES = 24

    def route_latency(self):
        if self.path.split("?")[0] == "/latency/index.html":
            self.send_html(
                "".join(
                    '<a href="p%d.html">p%d</a>\n' % (i, i)
                    for i in range(self.LATENCY_PAGES)
                )
            )
            return
        # LATENCY_LOG notes each request on arrival, not on the late answer.
        log = os.environ.get("LATENCY_LOG")
        if log:
            self.append_log(log, self.command + " " + self.path + "\n")
        time.sleep(self.LATENCY_SECONDS)
        self.send_html("late page")

    # --control breakpoints: pages, a PDF, an image, 404s and files of unknown
    # type, in link order, each answered after BP_SECONDS. r.bin and the
    # BP_REDIRECTS redirect, and err.html links a port nothing listens on.
    BP_LINKS = {
        "/bp/index.html": "a.html doc.pdf b.html m1.html c.html m2.html "
        "d.html m3.html e.html f.html",
        "/bp/cal.html": "k1.html cal/x.html k2.html no/n.html k3.html",
        "/bp/bin.html": "x0.bin r.bin e404.bin x2.bin",
        "/bp/err.html": "a.png http://127.0.0.1:%d/gone.html",
        "/bp/win.html": "w1 w4",
    }
    BP_REDIRECTS = {"/bp/w1": "w2", "/bp/w2": "w3.html", "/bp/w4": "w5.pdf"}
    BP_SECONDS = 0.2

    def route_bp(self):
        path = self.path.split("?")[0]
        if path == "/bp/guess.html":
            self.send_html('<script>f("cal/y/");</script>')
            return
        if path in self.BP_LINKS:
            links = self.BP_LINKS[path]
            if "%d" in links:
                with socket.socket() as s:
                    s.bind(("127.0.0.1", 0))
                    links = links % s.getsockname()[1]
            self.send_html(
                "".join('<a href="%s">%s</a>\n' % (n, n) for n in links.split())
            )
            return
        time.sleep(self.BP_SECONDS)
        if path == "/bp/r.bin":
            self.send_redirect("x1.bin")
        elif path in self.BP_REDIRECTS:
            self.send_redirect(self.BP_REDIRECTS[path])
        elif path.endswith("404.bin"):
            self.send_html("missing", status=404)
        elif path.endswith(".png"):
            self.send_raw(b"\x89PNG\r\n\x1a\n", "image/png")
        elif path.endswith(".bin"):
            self.send_raw(b"bin\n", "application/octet-stream")
        elif path.endswith(".pdf"):
            self.send_raw(b"%PDF-1.4 fake\n", "application/pdf")
        elif path.split("/")[-1].startswith("m"):
            self.send_html("missing", status=404)
        else:
            self.send_html("bp page")

    # A crawl that outlasts the one-minute -#Z statistics period (test 2601).
    STATPERIOD_SECONDS = 1.0
    STATPERIOD_PAGES = 64

    def route_statperiod(self):
        if self.path.split("?")[0] == "/statperiod/index.html":
            self.send_html(
                "".join(
                    '<a href="p%d.html">p%d</a>\n' % (i, i)
                    for i in range(self.STATPERIOD_PAGES)
                )
            )
            return
        time.sleep(self.STATPERIOD_SECONDS)
        self.send_html("slow page")

    # Repeated Content-Length fields: each file sends DUPCL_BODY under the
    # header values listed. Values that disagree must drop the response.
    DUPCL_BODY = b"0123456789abcdef"
    DUPCL_FILES = {
        "same.bin": ("16", "16"),
        "list.bin": ("16, 16",),
        "differ.bin": ("16", "8"),
        "differ-list.bin": ("16, 8",),
        "gap.bin": ("16,,8",),
        "long.bin": ("16", "8" + " " * 2100),
        # an interim 100 whose own lengths disagree frames nothing
        "continue.bin": ("16",),
    }

    def route_dupcl_index(self):
        self.send_html(
            "".join('<a href="%s">%s</a>\n' % (n, n) for n in self.DUPCL_FILES)
        )

    def route_dupcl_file(self):
        name = self.path.rsplit("/", 1)[1]
        lengths = self.DUPCL_FILES[name]
        self.close_connection = True
        head = b""
        if name == "continue.bin":
            head = b"HTTP/1.1 100 Continue\r\nContent-Length: 8\r\n"
            head += b"Content-Length: 9\r\n\r\n"
        head += b"HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
        for value in lengths:
            head += b"Content-Length: %s\r\n" % value.encode()
        try:
            self.wfile.write(head + b"Connection: close\r\n\r\n")
            if self.command != "HEAD":
                self.wfile.write(self.DUPCL_BODY)
            self.wfile.flush()
        except OSError:
            pass

    # -M (#77): p0 alone overruns it, and the cap must abort trickling p1..p3.
    def route_bigtrickle_index(self):
        self.send_html(
            "".join('\t<a href="p%d.bin">p%d</a>\n' % (i, i) for i in range(4))
        )

    # fast.bin overruns -M, which aborts slow.bin's stalled --update re-fetch.
    # slow.bin's complete local copy must survive (#77).
    slow_seen = 0

    def route_bigtrunc_index(self):
        self.send_html('\t<a href="fast.bin">fast</a>\n\t<a href="slow.bin">slow</a>\n')

    def route_bigtrunc_slow(self):
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(self.BIGFILE_BYTES))
        self.end_headers()
        if self.command == "HEAD":
            return
        # Count body fetches only, so a stray HEAD can't shift which pass stalls.
        Handler.slow_seen += 1
        first = Handler.slow_seen == 1
        try:
            if first:
                self.wfile.write(b"x" * self.BIGFILE_BYTES)
                self.wfile.flush()
            else:
                self.wfile.write(b"x" * 4096)
                self.wfile.flush()
                for _ in range(120):
                    self.wfile.write(b"x")
                    self.wfile.flush()
                    time.sleep(1.0)
        except OSError:
            pass

    # -M received-volume cap (#520): links to large 404 bodies. httrack receives
    # each (HTS_TOTAL_RECV climbs) but saves none, so saved stays far below -M.
    def route_maxrecv_index(self):
        self.send_html(
            "".join('\t<a href="r%d.bin">r%d</a>\n' % (i, i) for i in range(16))
        )

    def route_maxrecv_404(self):
        body = b"x" * self.BIGFILE_BYTES
        self.send_response(404, "Not Found")
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    # --changes (#714): these routes send 200 with no validators, so only a
    # payload comparison tells stable.* from moved.*.
    def route_changes_index(self):
        links = "".join(
            '\t<a href="%s">%s</a>\n' % (name, name)
            for name in (
                "stable.html",
                "moved.html",
                "stable.bin",
                "moved.bin",
                "redir.html",
                "flaky.bin",
                "coded.bin",
                "codedstable.bin",
                "sized.html",
                "reset.bin",
            )
        )
        seen = self.refetch_pass()
        if seen == 1:
            links += '\t<a href="doomed.html">doomed</a>\n'
        else:
            links += '\t<a href="fresh.html">fresh</a>\n'
        # transient.html appears on pass 2 only, so pass 3 has a deletion of
        # its own to purge.
        if seen == 2:
            links += '\t<a href="transient.html">transient</a>\n'
        self.send_html(links)

    def route_changes_stable(self):
        self.refetch_pass()
        self.send_raw(b"<html><body><p>CHANGES-STABLE</p></body></html>", "text/html")

    def route_changes_moved(self):
        pass1 = self.refetch_pass() == 1
        self.send_raw(
            b"<html><body><p>CHANGES-MOVED-V%d</p></body></html>" % (1 if pass1 else 2),
            "text/html",
        )

    def route_changes_stable_bin(self):
        self.refetch_pass()
        self.send_raw(
            b"CHANGES-STABLE-BIN\n" + b"\x00\x01\x02\xff" * 512,
            "application/octet-stream",
        )

    def route_changes_moved_bin(self):
        pass1 = self.refetch_pass() == 1
        self.send_raw(
            b"CHANGES-MOVED-BIN-V%d\n" % (1 if pass1 else 2)
            + b"\x03\x02\x01\xfe" * 512,
            "application/octet-stream",
        )

    def route_changes_doomed(self):
        self.refetch_pass()
        self.send_raw(b"<html><body><p>CHANGES-DOOMED</p></body></html>", "text/html")

    def route_changes_fresh(self):
        self.refetch_pass()
        self.send_raw(b"<html><body><p>CHANGES-FRESH</p></body></html>", "text/html")

    def route_changes_redir(self):
        self.send_response(302)
        self.send_header("Location", "/changes/redirtarget.html")
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_changes_redirtarget(self):
        self.refetch_pass()
        self.send_raw(b"<html><body><p>CHANGES-REDIR</p></body></html>", "text/html")

    # Direct-to-disk, and each pass's first body fetch dies mid-transfer. The
    # retry notifies again, so the accumulator keeps the first pre-run sample.
    FLAKY = b"CHANGES-FLAKY\n" + b"\x07\x06\x05\x04" * 512

    # A renamed redirect target changes this page's length on disk, but the
    # payload is identical and must count as unchanged.
    SIZED_SHORT = "s.html"
    SIZED_LONG = "s" * 40 + ".html"

    def route_changes_sized(self):
        self.refetch_pass()
        self.send_raw(
            b'<html><body><a href="sizedredir.html">t</a></body></html>',
            "text/html",
        )

    def route_changes_sizedredir(self):
        target = self.SIZED_SHORT if self.refetch_pass() == 1 else self.SIZED_LONG
        self.send_response(302)
        self.send_header("Location", "/changes/" + target)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def route_changes_sizedtarget(self):
        self.refetch_pass()
        self.send_raw(b"<html><body><p>SIZED-TARGET</p></body></html>", "text/html")

    # The decoded temp replaces the mirror file, so the old copy must be sampled
    # first. Both passes have one length, so only a digest tells them apart.
    def route_changes_coded(self):
        pass1 = self.refetch_pass() == 1
        body = b"CHANGES-CODED-V%d\n" % (1 if pass1 else 2) + b"\x11\x22" * 1024
        self.send_coded(self.gzipped(body), "application/octet-stream")

    # Control: same coding, same bytes on both passes.
    def route_changes_coded_stable(self):
        self.refetch_pass()
        body = b"CHANGES-CODED-STABLE\n" + b"\x33\x44" * 1024
        self.send_coded(self.gzipped(body), "application/octet-stream")

    def route_changes_flaky(self):
        if self.refetch_pass() % 2 == 1:
            self.send_truncated(self.FLAKY, "application/octet-stream")
        else:
            self.send_raw(self.FLAKY, "application/octet-stream")

    def route_changes_transient(self):
        self.refetch_pass()
        self.send_raw(
            b"<html><body><p>CHANGES-TRANSIENT</p></body></html>", "text/html"
        )

    # It answers once, then hangs up, so the file misses new.lst but survives.
    RESET = b"CHANGES-RESET\n" + b"\x21\x22\x23\x24" * 512

    def route_changes_reset(self):
        if self.refetch_pass() == 1:
            self.send_raw(self.RESET, "application/octet-stream")
        else:
            self.close_connection = True
            self.connection.close()

    # A second, independent mirror crawled with the cache off: nothing but the
    # bytes on disk can tell stable2 from ticker2, whose body differs every
    # fetch at a constant length.
    def route_changes2_index(self):
        self.refetch_pass()
        self.send_html('\t<a href="stable2.bin">s</a>\n\t<a href="ticker2.bin">t</a>\n')

    def route_changes2_stable(self):
        self.refetch_pass()
        self.send_raw(
            b"CHANGES2-STABLE-00\n" + b"\x55\xaa" * 512, "application/octet-stream"
        )

    def route_changes2_ticker(self):
        self.send_raw(
            b"CHANGES2-TICKER-%02d\n" % (self.refetch_pass() % 100) + b"\x55\xaa" * 512,
            "application/octet-stream",
        )

    # A --single-file mark in the charset, the one channel a body sweep cannot
    # see (#1069). It names pixel.svg, a real asset, so an expansion would show.
    SINGLEFILE_MARK_CHARSET = "pixel.svg#!0011223344556677.-.9"

    def route_singlefile_mark(self):
        self.send_raw(
            b"<html><head></head><body><p>charset</p></body></html>",
            "text/html; charset=" + self.SINGLEFILE_MARK_CHARSET,
        )

    FOREIGN_CHAIN = 5

    def route_foreign(self):
        # text/html on every path whatever the extension, and a chain to follow.
        name = urlsplit(self.path).path.rsplit("/", 1)[-1]
        step = re.fullmatch(r"c(\d+)\.html", name)
        n = int(step.group(1)) if step else 0
        if name == "pic.png" or n >= self.FOREIGN_CHAIN:
            self.send_html("")
        else:
            self.send_html(
                '\t<a href="c%d.html">next</a>\n\t<img src="pic.png" />\n' % (n + 1)
            )

    # Assets with true types, each naming a file only a parse can find.
    ASSETS = {
        "/asset/style.css": (b"body { background: url(bg.png); }\n", "text/css"),
        "/asset/script.js": (
            b'var i = new Image(); i.src = "pic2.png";\n',
            "application/x-javascript",
        ),
        "/asset/vector.svg": (
            b'<svg xmlns="http://www.w3.org/2000/svg">'
            b'<image href="inner.png" /></svg>\n',
            "image/svg+xml",
        ),
    }

    def route_asset(self):
        path = urlsplit(self.path).path
        if path in self.ASSETS:
            body, ctype = self.ASSETS[path]
            self.send_raw(body, ctype)
        else:
            self.send_raw(self.FAKE_PNG, "image/png")

    def route_ownedjar(self, path):
        """A page linking names a flat layout saves over the engine's own files.
        The mode file at the root picks what those links get: a 200 or (by
        default) a 404 setting a cookie, a dropped connection, a 304, or
        "jar": a binary 200 whose body is the file ownedjar.body."""
        if path.endswith("/page.html"):
            self.send_html(
                '<script id="jar" src="cookies.txt"></script>'
                '<script id="log" src="hts-log.txt"></script>'
                '<script id="note" src="notes.txt"></script>'
            )
            return
        try:
            with open(os.path.join(self.directory, "ownedjar.mode")) as f:
                mode = f.read().strip()
        except OSError:
            mode = "404"
        if mode == "drop":
            self.close_connection = True
            return
        if mode == "304":
            self.send_response(304)
            self.end_headers()
            return
        ctype = "text/plain"
        if mode == "jar":
            with open(os.path.join(self.directory, "ownedjar.body"), "rb") as f:
                body = f.read()
            ctype = "application/octet-stream"
        else:
            body = b"PUBLIC\n" if mode == "200" else b"gone\n"
        self.send_response(404 if mode == "404" else 200)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Set-Cookie", "sid=JAR-SECRET; Path=/")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    # --- a web-font stylesheet, Google Fonts' shape (#139) -----------------
    # The <link> names an extension-less path, which no default scan rule can
    # match, and the sheet's own url() assets sit on this same foreign host.
    # Every url is absolute, on one line, so a scan reading a scheme's // as a
    # comment loses every asset after the first.

    def route_fetchmeta(self):
        """A page naming one resource per destination, each echoing the
        request headers it was fetched with (Sec-Fetch-*)."""
        name = urlsplit(self.path).path.rsplit("/", 1)[-1]
        scheme = "https" if hasattr(self.connection, "cipher") else "http"
        port = self.server.server_address[1]
        here = "%s://127.0.0.1:%d/fetchmeta/" % (scheme, port)
        other = "%s://localhost:%d/fetchmeta/" % (scheme, port)
        echo = "PATH %s\n%s" % (self.path, self.headers)
        if name == "index.html":
            body = (
                "<html><!--%s--><head>"
                '<link rel="stylesheet" href="style.css">'
                '<link rel="stylesheet" href="%sxstyle.css">'
                '<link rel="canonical" href="canon.html">'
                '<script src="app.js"></script></head><body>'
                '<img src="img.png"><img src="bounce.png">'
                '<iframe src="frame.html"></iframe>'
                '<a href="page.html">p</a><a href="%scross.html">x</a>'
                '<a href="moved.html">m</a><img src="noext">'
                '<a href="named.html" target="main">n</a>'
                '<a href="based.html">b</a>'
                "</body></html>" % (echo, other, other)
            )
            self.send_raw(body.encode(), "text/html")
        elif name == "style.css":
            css = (
                "/*%s*/ @font-face{src:url(font.woff2)} body{background:url(bg.png)}"
                " div{background:url(bg.svg)}"
            )
            self.send_raw((css % echo).encode(), "text/css")
        elif name == "xstyle.css":
            # xfont sits on the page's origin, so it is same-origin, and
            # cfont is cross-site.
            css = (
                "/*%s*/ @font-face{src:url(%sxfont.woff2)}"
                " @font-face{src:url(cfont.woff2)}"
            )
            self.send_raw((css % (echo, here)).encode(), "text/css")
        elif name == "frame.html":
            body = (
                '<meta http-equiv="refresh" content="0; url=refreshed.html">'
                '<a href="inframe.html">f</a>'
            )
            self.send_raw((body + echo).encode(), "text/html")
        elif name == "named.html":
            body = '<a href="from-named.html">f</a>\n'
            self.send_raw((body + echo).encode(), "text/html")
        elif name == "based.html":
            body = '<base target="_top"><a href="from-based.html">f</a>\n'
            self.send_raw((body + echo).encode(), "text/html")
        elif name == "applet.html":
            # The parser rewrites this tag in place between its two links.
            # The tag is read up to the '<' only: crossorigin moves behind it.
            body = (
                "<applet src=a.png code=A.class"
                " crossorigin codebase=C< background=b.png></applet>"
            )
            self.send_raw(body.encode(), "text/html")
        elif name == "start.html":
            self.send_redirect(here + "index.html")
        # Each chain leaves for localhost and comes back, so it is cross-site.
        elif name in ("bounce.png", "moved.html", "noext"):
            self.send_redirect(other + "hop-" + name)
        elif name.startswith("hop-"):
            self.send_redirect(here + "landed-" + name[4:])
        else:
            types = {
                "png": "image/png",
                "js": "text/javascript",
                "woff2": "font/woff2",
                "html": "text/html",
                "svg": "image/svg+xml",
            }
            ctype = types.get(name.rsplit(".", 1)[-1], "text/plain")
            self.send_raw(echo.encode(), ctype)

    def route_webfont(self):
        name = urlsplit(self.path).path.rsplit("/", 1)[-1]
        base = "http://127.0.0.1:%d/webfont/" % self.server.server_address[1]
        if name == "css":
            self.send_raw(
                (
                    "/*url(%shidden.webp)*/@font-face{font-family:'F';"
                    "src:url(%sface.ttf) format('truetype');}"
                    "body{background:url(%sbg.webp);}" % (base, base, base)
                ).encode(),
                "text/css",
            )
        elif name == "boot.js":
            self.send_raw(
                (
                    '// var hidden = "%sjshidden.webp";\n'
                    'var seen = "%sjsseen.webp";\n' % (base, base)
                ).encode(),
                "application/x-javascript",
            )
        else:
            # Each body names itself, so a test can tell it from an error page.
            body = ("webfont asset %s\n" % name).encode()
            self.send_raw(body, "font/ttf" if name.endswith(".ttf") else "image/webp")

    # --- a page whose local name comes from its cached type (#1421) ---------
    # page.php answers text/html, so it mirrors as page.html. It then fails to
    # answer on two consecutive updates, answers again on the fourth crawl, and
    # fails again for the two the cache-prioritary arm needs.

    def namedrift_crawl(self):
        """Which crawl this is: the index never fails, so its fetch count is
        the crawl number even when a retry re-fetches the page."""
        return Handler.REFETCH_SEEN.get("/namedrift/index.html", 1)

    def route_namedrift_index(self):
        links = '\t<a href="page.php">page</a>\n'
        if self.refetch_pass() <= 3:  # stale.html leaves the site for crawl 4
            links += '\t<a href="stale.html">stale</a>\n'
        self.send_html(links)

    def route_namedrift_page(self):
        if self.namedrift_crawl() in (2, 3, 5, 6):
            self.send_cut_headers()
        else:
            self.send_html('\t<a href="kid.html">kid</a>\n')

    def route_namedrift_kid(self):
        self.send_raw(b"<html><body><p>NAMEDRIFT-KID</p></body></html>", "text/html")

    def route_namedrift_stale(self):
        self.send_raw(b"<html><body><p>NAMEDRIFT-STALE</p></body></html>", "text/html")

    # --- a URL whose type changes between crawls ----------------------------
    # /typeflip/<mode>/: "topdf" and "tohtml" flip about and about.php after the
    # first crawl, "pdf" and "html" never do. In "keep", doc.pdf and file answer
    # 304 on the update, while gone.pdf, lost and page answer 404. In "redir", a
    # becomes a redirect to old, which becomes a PDF. In "swap" and "swapflip",
    # p?QUERY is a PDF holding QUERY, but swapflip's p?a=2&b=1 starts as HTML.

    # Pages for the Skip cases of test 3057, whose slow.gif holds a socket.
    def route_skipadd(self, path):
        name = path[len("/skipadd/") :]
        gif = b"GIF89a\x01\x00\x01\x00\x00\x00\x00;"
        if name == "index.html":
            self.send_html('<a href="a.html">a</a> <a href="slow.gif">s</a>')
        elif name == "parse.html":
            self.send_html("".join('<a href="%s">%s</a>' % (n, n) for n in "rcde"))
        elif name == "wait.html":
            self.send_html('<a href="slow.gif">s</a> <a href="a.html">a</a>')
        elif name == "hop.html":
            self.send_html('<a href="/hops/tolocalmap">h</a> <a href="e">e</a>')
        elif name == "nest.html":
            self.send_html("".join('<a href="n%d">n</a>' % i for i in range(1, 9)))
        elif name == "a.html":
            self.send_html("a")
        elif name == "slow.gif":
            time.sleep(3)
            self.send_raw(gif, "image/gif")
        elif name == "r":
            self.send_raw(b"", "text/plain", [("Location", "t")], status=302)
        elif name == "cu/":  # a --clean-urls same-file redirect
            time.sleep(1)
            self.send_raw(b"", "text/plain", [("Location", "/skipadd/cu")], status=301)
        elif name == "cu":
            self.send_html("cu")
        elif name == "map.xml":
            time.sleep(1)
            body = (
                '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">'
                "<url><loc>http://%s/skipadd/u1</loc></url></urlset>"
                % self.headers.get("Host", "")
            )
            self.send_raw(body.encode(), "application/xml")
        elif name in ("t", "c", "d", "e", "u1", "u2", "u3") or (
            name[:1] == "n" and name[1:].isdigit()
        ):
            time.sleep(0.5)
            self.send_raw(gif, "image/gif")
        else:
            self.send_error(404)

    def route_typeflip(self):
        parts = urlsplit(self.path).path.split("/")
        mode, name = parts[2], "/".join(parts[3:])
        links = {
            "keep": ("doc.pdf", "file", "gone.pdf", "lost", "page"),
            "redir": ("a", "old"),
            "swap": ("p?a=1&b=2", "p?a=2&b=1"),
            "swapflip": ("p?a=2&b=1", "p?a=1&b=2"),
        }.get(mode, ("about", "about.php"))
        if name == "index.html":
            self.refetch_pass()  # counts the crawls of this mode
            self.send_html("".join('\t<a href="%s">x</a>\n' % n for n in links))
            return
        crawl = Handler.REFETCH_SEEN.get("/typeflip/%s/index.html" % mode, 1)
        query = urlsplit(self.path).query
        if mode in ("swap", "swapflip") and name == "p":
            if mode == "swapflip" and query == "a=2&b=1" and crawl <= 1:
                self.send_html("\t<p>TYPEFLIP-%s</p>\n" % query)
            else:
                body = "%%PDF-1.4\nTYPEFLIP-%s\n" % query
                self.big_send(body.encode(), "application/pdf")
            return
        if name not in links:
            self.send_error(404)
            return
        if mode == "keep":
            if name in ("gone.pdf", "lost", "page") and crawl > 1:
                self.send_error(404)
            elif name == "page":
                self.send_html("\t<p>TYPEFLIP-PAGE</p>\n")
            else:
                self.big_send(b"%PDF-1.4\nTYPEFLIP-KEEP\n", "application/pdf")
            return
        if mode == "redir" and name == "a" and crawl > 1:
            self.send_response(301)
            self.send_header("Content-Type", "text/html")
            self.send_header("Location", "old")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        first = {"topdf": "html", "tohtml": "pdf", "redir": "html"}.get(mode, mode)
        later = {"topdf": "pdf", "tohtml": "html", "redir": "pdf"}.get(mode, mode)
        kind = first if crawl <= 1 else later
        marker = "TYPEFLIP-%s-%s" % (name, kind)
        if kind == "pdf":
            self.send_raw(("%%PDF-1.4\n%s\n" % marker).encode(), "application/pdf")
        else:
            self.send_raw(
                ("<html><body><p>%s</p></body></html>" % marker).encode(), "text/html"
            )

    # --- a redirect to a target whose type is not the link's name's ---------
    # The names in REDIRTYPE_LATE answer on the first crawl and redirect later.
    REDIRTYPE_TEXT = b"REDIRTYPE <script>document.title = 1</script>\n"
    REDIRTYPE_PNG = b"\x89PNG\r\n\x1a\nREDIRTYPE-PNG"
    REDIRTYPE_SVG = b'<svg xmlns="http://www.w3.org/2000/svg">REDIRTYPE-SVG</svg>'
    REDIRTYPE_MOVED = {
        "dl/": "up/dl.txt",
        "av/": "up/av.png",
        "isvg/": "up/i.svg",
        "itxt/": "up/i.txt",
        "st/": "up/st.css",
        "sc/": "up/sc.js",
        "st2/": "up/st.txt",
        "sc2/": "up/sc.txt",
        "sc3/": "up/sc.css",
        "sv/": "up/sv.svg",
        "f12": "up/note.txt",
        "pic": "up/pic.svg",
        "x.txt": "up/x.png",
        "s.svg": "up/s.txt",
        "blob.qqq": "up/blob.txt",
        "q.svg": "up/q.svg?v=1",
    }
    REDIRTYPE_LATE = {
        "f12": "text/html",
        "pic": "image/svg+xml",
        "x.txt": "text/plain",
        "s.svg": "image/svg+xml",
        "blob.qqq": "application/x-qqq",
        "q.svg": "image/svg+xml",
    }
    REDIRTYPE_TARGETS = {
        ".txt": (REDIRTYPE_TEXT, "text/plain"),
        ".png": (REDIRTYPE_PNG, "image/png"),
        ".svg": (REDIRTYPE_SVG, "image/svg+xml"),
        ".css": (b"p{} /* REDIRTYPE-CSS */", "text/css"),
        ".js": (b"var REDIRTYPE_JS;", "application/javascript"),
    }

    def route_redirtype(self, path):
        name = path[len("/redirtype/") :]
        first = Handler.REFETCH_SEEN.get("redirtype", 1) <= 1
        ext = "." + name.rsplit(".", 1)[-1]
        if name == "index.html":
            Handler.REFETCH_SEEN["redirtype"] = self.refetch_pass()
            self.send_html(
                '<a href="f12">f</a> <a href="dl/">d</a> <img src="av/">'
                ' <a href="pic">s</a> <img src="isvg/"> <img src="itxt/">'
                ' <a href="x.txt">x</a> <a href="s.svg">s</a>'
                ' <a href="blob.qqq">b</a> <a href="q.svg">q</a>'
                ' <link rel="stylesheet" href="st/"><script src="sc/"></script>'
                ' <script src="sv/"></script> <link rel="stylesheet" href="st2/">'
                ' <script src="sc2/"></script> <script src="sc3/"></script>'
            )
        elif name in self.REDIRTYPE_LATE and first:
            body = b"<p>REDIRTYPE-PREVIEW</p>"
            if self.REDIRTYPE_LATE[name] == "image/svg+xml":
                body = self.REDIRTYPE_SVG.replace(b"SVG", b"OLD")
            self.send_raw(body, self.REDIRTYPE_LATE[name])
        elif name in self.REDIRTYPE_MOVED:
            target = "/redirtype/" + self.REDIRTYPE_MOVED[name]
            self.send_raw(b"", "text/html", [("Location", target)], status=302)
        elif name.startswith("up/") and ext in self.REDIRTYPE_TARGETS:
            self.send_raw(*self.REDIRTYPE_TARGETS[ext])
        else:
            self.send_error(404)

    # --- two URLs whose save names collide, in flipping order (#1421) -------
    # dupe.php answers text/html, so it wants dupe.html, which dupe.html also
    # wants. Whichever the index lists first takes it, and the index reorders
    # them from crawl 2 on.

    def collide_crawl(self):
        return Handler.REFETCH_SEEN.get("/collide/index.html", 1)

    def route_collide_index(self):
        n = self.refetch_pass()
        order = ["dupe.php", "dupe.html"] if n == 1 else ["dupe.html", "dupe.php"]
        self.send_html("".join('\t<a href="%s">d</a>\n' % u for u in order))

    def route_collide_php(self):
        if self.collide_crawl() == 1:
            self.send_html("\t<p>COLLIDE-PHP</p>\n")
        else:
            self.send_cut_headers()

    def route_collide_html(self):
        self.send_raw(b"<html><body><p>COLLIDE-HTML</p></body></html>", "text/html")

    # --- a failed hub with no cache left at all (#1414's fallback) ----------
    # Only a mirror with no cache left reaches the guess-from-file typing arm.

    def route_nocachefail_index(self):
        self.send_html('\t<a href="nhub.html">hub</a>\n')

    def route_nocachefail_hub(self):
        if self.refetch_pass() == 1:
            self.send_html('\t<a href="nkid.html">kid</a>\n')
        else:
            self.send_cut_headers()

    def route_nocachefail_kid(self):
        self.send_raw(b"<html><body><p>NOCACHE-KID</p></body></html>", "text/html")

    # Same, on a blob whose name says hypertext and whose bytes do not: the arm
    # that types the kept copy by name is the one #1430's binary check guards.
    NOCACHE_BLOB = b"\x89PNG\r\n\x1a\n" + b"\x00" * 64

    def route_nocacheblob_index(self):
        links = '\t<a href="blob.html">blob</a>\n'
        if self.refetch_pass() == 1:  # bgone.html leaves the site afterwards
            links += '\t<a href="bgone.html">gone</a>\n'
        self.send_html(links)

    def route_nocacheblob_blob(self):
        if self.refetch_pass() == 1:
            self.send_raw(self.NOCACHE_BLOB, "text/html")
        else:
            self.send_cut_headers()

    def route_nocacheblob_gone(self):
        self.send_raw(b"<html><body><p>NOCACHE-GONE</p></body></html>", "text/html")

    # --- an undeclared Content-Type on a failing hub (#1415) ---------------
    # Same shape as /hubfail/, on a link whose type the server never declared.
    # page/ is the control that still holds the purge back.
    CTPURGE_TYPES = {
        "empty": "",  # header sent with no value
        "none": None,  # no header at all
        "octet": "application/octet-stream",
        "page": "text/html",
    }
    CTPURGE_BLOB = b"\x89PNG\r\n\x1a\n" + b"\x00" * 64
    # sniffs as a page, so its name stays one, yet its NULs make it binary
    CTPURGE_PAGEBLOB = b"<html>\n\n" + b"\x00" * 64
    CTPURGE_HUB = (
        b'<html><body><p>CTPURGE-HUB</p><a href="child.html">c</a></body></html>'
    )

    # Pages carrying NUL bytes, to pin the ratio and floor the untyped-body
    # binary check keeps: each must still be scanned, so its child is mirrored.
    #   few    2 NULs in a short page -- over the ratio, under the floor
    #   many  15 NULs in ~2 KB       -- over the floor, under the ratio
    #   typed 30 NULs, but text/html -- declared, so the check never applies
    CTPURGE_NULLS = {"few.php": (2, 0), "many.php": (15, 1900), "typed.html": (30, 0)}

    def route_ctpurge_nulls(self, name):
        if name == "index.html":
            return self.send_html(
                "".join('\t<a href="%s">p</a>\n' % p for p in self.CTPURGE_NULLS)
            )
        if name in self.CTPURGE_NULLS:
            nuls, pad = self.CTPURGE_NULLS[name]
            child = "c%s.html" % name.split(".")[0]
            body = (
                b'<body><p>CTPURGE-NULL</p><a href="%s">c</a>' % child.encode()
                + b" " * pad
                + b"\x00" * nuls
                + b"</body>"
            )
            return self.send_raw(body, "text/html" if name.endswith(".html") else None)
        if name.startswith("c") and name.endswith(".html"):
            return self.send_raw(
                b"<html><body><p>CTPURGE-NULLCHILD</p></body></html>", "text/html"
            )
        self.send_error(404)

    def route_ctpurge(self):
        case, _, name = urlsplit(self.path).path[len("/ctpurge/") :].partition("/")
        if case == "nulls":
            return self.route_ctpurge_nulls(name)
        if case == "dyn":
            return self.route_ctpurge_dyn(name)
        if case == "twice":
            return self.route_ctpurge_twice(name)
        ctype = self.CTPURGE_TYPES.get(case)
        target = "hub.html" if case == "page" else "blob.bin"
        if name == "index.html":
            links = '\t<a href="%s">hub</a>\n' % target
            if self.refetch_pass() <= 1:  # gone.html leaves the site for crawl 2
                links += '\t<a href="gone.html">gone</a>\n'
            self.send_html(links)
        elif name == target:
            # Cuts off both attempts the second crawl's --retries=1 buys.
            if self.refetch_pass() >= 2:
                self.send_cut_headers()
            elif case == "page":
                self.send_raw(self.CTPURGE_HUB, ctype)
            else:
                self.send_raw(self.CTPURGE_BLOB, ctype)
        elif name == "child.html":
            self.send_raw(
                b"<html><body><p>CTPURGE-CHILD</p></body></html>", "text/html"
            )
        elif name == "gone.html":
            self.send_raw(b"<html><body><p>CTPURGE-GONE</p></body></html>", "text/html")
        else:
            self.send_error(404)

    # An untyped blob that sniffs as a page, failing two updates in a row.
    def route_ctpurge_twice(self, name):
        if name == "index.html":
            links = '\t<a href="blob.html">blob</a>\n'
            if self.refetch_pass() <= 2:  # gone.html leaves for the third crawl
                links += '\t<a href="gone.html">gone</a>\n'
            return self.send_html(links)
        if name == "blob.html":
            if self.refetch_pass() >= 2:
                return self.send_cut_headers()
            return self.send_raw(self.CTPURGE_PAGEBLOB, None)
        if name == "gone.html":
            return self.send_raw(
                b"<html><body><p>CTPURGE-GONE</p></body></html>", "text/html"
            )
        self.send_error(404)

    # A dynamic page and a blob, both left untyped: the page must still be
    # scanned, and the blob must reach disk with its bytes intact.
    def route_ctpurge_dyn(self, name):
        if name == "index.html":
            return self.send_html(
                '\t<a href="hub.php">hub</a>\n\t<a href="blob.php">blob</a>\n'
            )
        if name == "hub.php":
            return self.send_raw(self.CTPURGE_HUB, None)
        if name == "blob.php":
            return self.send_raw(self.CTPURGE_BLOB, None)
        if name == "child.html":
            return self.send_raw(
                b"<html><body><p>CTPURGE-CHILD</p></body></html>", "text/html"
            )
        self.send_error(404)

    def basic_refused(self, login, realm):
        """Reply 401 and return True unless the request carries LOGIN."""
        if (
            self.headers.get("Authorization")
            == "Basic " + base64.b64encode(login).decode()
        ):
            return False
        # the body names the login that came, so a mirror shows which
        body = ("REFUSED %s" % self.headers.get("Authorization")).encode()
        self.send_response(401)
        self.send_header("WWW-Authenticate", 'Basic realm="%s"' % realm)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
        return True

    # Basic auth, so a test can tell a credential that arrived from one the
    # engine dropped. child.html carries no userinfo: reaching it needs the
    # credentials the engine stored for the directory.
    def route_basicauth(self):
        if self.basic_refused(b"user:secret", "t"):
            return
        if self.path.endswith("/child.html"):
            body = b"<html><body>AUTHED-CHILD</body></html>"
        else:
            # Absolute and credential-free, so following it needs the stored
            # prefix rather than the parent URL's own userinfo.
            child = "http://%s/basicauth/child.html" % self.headers.get("Host")
            body = (
                '<html><body>AUTHED<a href="%s">c</a></body></html>' % child
            ).encode()
        self.send_raw(body, "text/html")

    # /loginscope/: pub/ c/ and x/ need no login, d/ and y/ refuse every one, the
    # other folders want user:secret, so LOGIN-SENT-TO shows where it went.
    # A page shows the number in the root's loginscope.rev, which v/keep.html
    # must be 1 to accept the login.
    LOGINSCOPE_PAGES = {
        "a/index.html": '<a href="/loginscope/pub/hello.html">h</a>'
        '<a href="../b/page.html">b</a><a href="sub/in.html">s</a>'
        '<a href="../d/never.html">d</a><a href="based.html">x</a>'
        '<a href="http://user:secret@%(host)s/loginscope/c/x.html">c</a>'
        '<a href="http://localhost:%(port)s/loginscope/b/other.html">o</a>'
        '<img src="../m/moved.png"><a href="sub/based.html">sb</a>'
        '<a href="sub/other.html">so</a>'
        '<img src="../g/img.png"><a href="../pub/missing.html">m</a>'
        '<a href="http://wrong:w@%(host)s/loginscope/e/x.html">e</a>'
        '<a href="../h/page.html">h</a><a href="../k/flaky.html">k</a>'
        '<a href="../n/data">n</a><a href="../t/probe.html">t</a>'
        '<a href="../y/data">y</a>'
        '<a href="http://%(long)s:x@%(host)s/loginscope/l/long.html">l</a>',
        "a/based.html": '<base href="sub/"><a href="../../pub/based.html">p</a>',
        "a/sub/in.html": "IN",
        "a/sub/based.html": '<base href="/loginscope/a/sub/">'
        '<a href="q.html">q</a><img src="i.png">'
        '<a href="/loginscope/a/sub/r.html">r</a>'
        '<a href="/loginscope/pub/rooted.html">p</a>',
        "a/sub/r.html": "R",
        "pub/rooted.html": "ROOTED",
        "a/sub/other.html": '<base href="http://localhost:%(port)s/loginscope/a/sub/">'
        '<a href="w.html">w</a>',
        "a/sub/w.html": "W",
        "a/sub/q.html": "Q",
        "a/sub/i.png": "",
        "b/page.html": "B",
        "b/other.html": "O",
        "l/long.html": "L",
        "d/never.html": "D",
        "y/data": "",
        "f/moved.png": "",
        "e/x.html": "E",
        "g/img.png": "",
        "h/page.html": "H",
        "k/flaky.html": "K",
        "n/data": "",
        "t/probe.html": "T",
        "c/x.html": '<a href="http://%(host)s/loginscope/c/y.html">y</a>',
        "c/y.html": "Y",
        "pub/hello.html": '<a href="own.html">o</a>',
        "pub/own.html": "OWN",
        "pub/based.html": "BASED",
        "x/p1.html": "P1",
        "x/p2.html": '<a href="../z/s.html">s</a>',
        "z/s.html": "S",
        "p/index.html": "".join(
            '<a href="../s/%d.html">%d</a>' % (i, i) for i in range(1, 7)
        )
        + '<a href="../v/keep.html">k</a><a href="../w/same.html">s</a>',
        "v/keep.html": "",
        "w/same.html": "",
        "a/hops.html": '<a href="../x/r0">r</a>',
        "q/data": "",
        "a/long.html": '<a href="../U%(long)s/p.html">u</a>',
    }
    # x/r0 to x/r5 redirect, six hops, to q/data, which wants the login
    LOGINSCOPE_PAGES.update(("x/r%d" % i, "") for i in range(6))
    LOGINSCOPE_PAGES.update(("s/%d.html" % i, "S%d" % i) for i in range(1, 7))
    # k/flaky.html fails once with the login, so its login retry is not charged
    loginscope_flaky = [True]

    def loginscope_rev(self):
        try:
            with open(os.path.join(self.directory, "loginscope.rev")) as f:
                return f.read().strip()
        except OSError:
            return "1"

    def route_loginscope(self):
        name = urlsplit(self.path).path[len("/loginscope/") :]
        sys.stderr.write("LOGINSCOPE-%s %s\n" % (self.command, name))
        if self.command == "HEAD" and self.headers.get("Authorization"):
            sys.stderr.write("LOGIN-SENT-TO /loginscope/%s HEAD\n" % name)
        sys.stderr.flush()
        # U<long>/p.html: too long a folder to file a login for, public at rev 1
        if re.match(r"Uu{995}/p\.html$", name):
            if self.loginscope_rev() == "1":
                return self.send_raw(b"LS-long rev=1", "text/html")
            name = "d/never.html"
        if name not in self.LOGINSCOPE_PAGES and name != "m/moved.png":
            return self.send_error(404)
        want = "Basic " + base64.b64encode(b"user:secret").decode()
        folder = name.split("/", 1)[0]
        rev = self.loginscope_rev()
        if (
            folder in ("d", "y")
            or (name == "v/keep.html" and rev != "1")
            or (
                folder not in ("pub", "c", "x")
                and self.headers.get("Authorization") != want
            )
        ):
            # s/ refuses slowly, so all its pages are in flight bare together
            if folder == "s":
                time.sleep(0.3)
            self.send_response(401)
            self.send_header("WWW-Authenticate", 'Basic realm="t"')
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if name == "m/moved.png":
            return self.send_redirect("/loginscope/f/moved.png")
        if re.match(r"x/r\d$", name):
            hop = int(name[3:]) + 1
            return self.send_redirect(
                "/loginscope/" + ("x/r%d" % hop if hop < 6 else "q/data")
            )
        if name == "k/flaky.html" and self.loginscope_flaky[0]:
            self.loginscope_flaky[0] = False
            return self.send_error(500)
        if name == "w/same.html":
            lastmod = (("Last-Modified", BIG_LASTMOD),)
            if self.headers.get("If-Modified-Since"):
                sys.stderr.write("LOGINSCOPE-304 %s\n" % name)
                sys.stderr.flush()
                return self.send_raw(b"", "text/html", lastmod, status=304)
            return self.send_raw(b"LS-w/same.html", "text/html", lastmod)
        host = self.headers.get("Host")
        body = self.LOGINSCOPE_PAGES[name] % {
            "host": host,
            "port": host.rsplit(":", 1)[1],
            "long": "u" * (800 if name == "a/index.html" else 995),
        }
        if name.endswith(".png") or name in ("n/data", "q/data"):
            return self.send_raw(("LS-%s" % name).encode(), "image/png")
        self.send_raw(
            ("<html><body>LS-%s rev=%s %s</body></html>" % (name, rev, body)).encode(),
            "text/html",
        )

    # A second protected folder, on guest:guest, linking its child by path.
    def route_guestauth(self):
        if self.basic_refused(b"guest:guest", "g"):
            return
        if self.path.endswith("/child.html"):
            body = b"<html><body>GUEST-CHILD</body></html>"
        else:
            body = b'<html><body>GUEST<a href="child.html">c</a></body></html>'
        self.send_raw(body, "text/html")

    # A redirect into /basicauth/ that names the login in its Location.
    def route_loginmoved(self):
        self.send_redirect(
            "http://user:secret@%s/basicauth/%s"
            % (self.headers.get("Host"), self.path.rsplit("/", 1)[1])
        )

    # --- a 100 Continue ahead of a header-less response (#1740) -------------
    # The interim block is not the final response's headers, so the WARC record
    # must carry what /warc100/plain.html (the same reply, no 100) produces.
    WARC100_INTERIM_BODY = b"<html><body><p>WARC100-INTERIM</p></body></html>\r\n\r\n"
    WARC100_PLAIN_BODY = b"<html><body><p>WARC100-NOINTER</p></body></html>\r\n\r\n"

    def send_bare_body(self, body, interim_fields=None):
        """HTTP/0.9-style reply: no status line and no headers, end-of-body is
        the close. httrack takes its "bogus server" branch on the leading '<'.
        INTERIM_FIELDS, when given, go in a 100 Continue sent first."""
        self.close_connection = True
        try:
            if interim_fields is not None:
                self.wfile.write(
                    b"HTTP/1.1 100 Continue\r\n" + interim_fields + b"\r\n\r\n"
                )
                self.wfile.flush()
            self.wfile.write(body)
            self.wfile.flush()
            self.connection.shutdown(socket.SHUT_WR)  # end-of-body, not a reset
        except OSError:
            pass

    def route_warc100_index(self):
        self.send_html(
            '\t<a href="interim.html">interim</a>\n'
            '\t<a href="plain.html">plain</a>\n'
            '\t<a href="normal.html">normal</a>\n'
        )

    def route_warc100_interim(self):
        self.send_bare_body(
            self.WARC100_INTERIM_BODY, interim_fields=b"X-Interim-Header: yes"
        )

    def route_warc100_plain(self):
        self.send_bare_body(self.WARC100_PLAIN_BODY)

    def route_warc100_normal(self):
        """A 100 ahead of a real response: the record keeps the real headers."""
        body = b"<html><body><p>WARC100-NORMAL</p></body></html>\r\n"
        self.close_connection = True
        try:
            self.wfile.write(b"HTTP/1.1 100 Continue\r\nX-Interim-Header: yes\r\n\r\n")
            self.wfile.flush()
            self.wfile.write(
                b"HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n"
                b"X-Final-Header: yes\r\nConnection: close\r\n"
                b"Content-Length: %d\r\n\r\n" % len(body)
            )
            self.wfile.write(body)
            self.wfile.flush()
        except OSError:
            pass

    # --- framing fields inside an interim 100 ------------------------------
    # Each /interim/ page equals its /interim/plain- twin, sent without the 100.
    INTERIM_BARE = {
        # a 1-byte chunk size, far below the bytes already held
        "chunked": (b"Transfer-Encoding: chunked", b"<html>\n\n1\r\n" + b"B" * 2000),
        "empty": (b"Content-Length: 0", b"<p>INTERIM-EMPTY " + b"A" * 30 + b"</p>"),
    }

    def route_interim_index(self):
        self.send_html(
            "".join(
                '\t<a href="%s.html">x</a><a href="plain-%s.html">y</a>\n' % (n, n)
                for n in ("chunked", "empty", "sized", "gzipped")
            )
        )

    def route_interim_page(self):
        name = self.path.rsplit("/", 1)[-1][: -len(".html")]
        plain = name.startswith("plain-")
        name = name[len("plain-") :] if plain else name
        if name in self.INTERIM_BARE:
            field, body = self.INTERIM_BARE[name]
            self.send_bare_body(body, None if plain else field)
            return
        # the 100 repeats the final Content-Encoding: still one coding
        gzipped = name == "gzipped"
        self.close_connection = True
        try:
            if not plain:
                self.wfile.write(
                    b"HTTP/1.1 100 Continue\r\n%s\r\n\r\n"
                    % (
                        b"Content-Encoding: gzip"
                        if gzipped
                        else b"Transfer-Encoding: chunked"
                    )
                )
            body = b"<p>INTERIM-%s</p>\n" % name.upper().encode()
            extra = b""
            if gzipped:
                body = gzip.compress(body, mtime=0)
                extra = b"Content-Encoding: gzip\r\n"
            self.wfile.write(
                b"HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n%s"
                b"Connection: close\r\nContent-Length: %d\r\n\r\n" % (extra, len(body))
                + body
            )
            self.wfile.flush()
            self.connection.shutdown(socket.SHUT_WR)
        except OSError:
            pass

    # A 200 cut at half, then a chunked 206 with the rest on the Range retry.
    RESUME_CHUNKED_BODY = bytes(range(256)) * 32

    def route_resume_chunked(self):
        body = self.RESUME_CHUNKED_BODY
        half = len(body) // 2
        self.close_connection = True
        if self.headers.get("Range") == "bytes=%d-" % half:
            self.send_response(206)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header(
                "Content-Range", "bytes %d-%d/%d" % (half, len(body) - 1, len(body))
            )
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            rest = body[half:]
            for i in range(0, len(rest), 1000):
                piece = rest[i : i + 1000]
                self.wfile.write(b"%X\r\n" % len(piece) + piece + b"\r\n")
            self.wfile.write(b"0\r\n\r\n")
        else:
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body[:half])
        self.wfile.flush()

    def route_resume_chunked_index(self):
        self.send_html('\t<a href="file.bin">file</a><a href="whole.bin">whole</a>\n')

    def route_resume_chunked_whole(self):
        self.send_raw(self.RESUME_CHUNKED_BODY, "application/octet-stream")

    # A gzip-labelled text file whose body does not decode.
    def route_codedfail_index(self):
        self.send_html('\t<a href="notes.txt">notes</a>\n')

    def route_codedfail_notes(self):
        self.send_coded(b"\x1f\x8b\x08\x00broken", "text/plain")

    # A playlist already on disk, with no cache entry: a plain GET gets a 304.
    def route_stale_index(self):
        self.send_html('\t<a href="nm.m3u">a</a>\n')

    def route_stale_notmodified(self):
        self.close_connection = True
        m = re.match(r"bytes=(\d+)-$", self.headers.get("Range", ""))
        if m:  # a 206 typed as a page is refused, and the retry has no Range
            start = int(m.group(1))
            self.send_response(206)
            self.send_header("Content-Type", "text/html")
            self.send_header(
                "Content-Range", "bytes %d-%d/%d" % (start, start, start + 1)
            )
            self.send_header("Content-Length", "1")
            self.end_headers()
            self.wfile.write(b"x")
        else:
            self.send_response(304)
            self.end_headers()

    # An empty gzip-coded playlist, and replies longer than their Content-Length.
    def route_unsaved_index(self):
        self.send_html(
            '\t<a href="emptygz.m3u">a</a><a href="overlong.m3u">b</a>'
            '<a href="overlong.bin">c</a>\n'
        )

    def route_unsaved_emptygz(self):
        # no Content-Length: the close ends the empty body
        self.close_connection = True
        self.send_response(200)
        self.send_header("Content-Type", "audio/x-mpegurl")
        self.send_header("Content-Encoding", "gzip")
        self.end_headers()

    def route_unsaved_overlong(self):
        body = b"/unsaved/track-1\n"
        self.close_connection = True
        self.send_response(200)
        self.send_header("Content-Type", "audio/x-mpegurl")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body + b"/unsaved/EXTRA\n")

    def route_unsaved_overlong_bin(self):
        body = b"A" * 10
        self.close_connection = True
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body + b"EXTRA")

    # Raw responses for the header reader, sent whole or one byte per write. A
    # reader that takes bytes past the blank line corrupts the body.
    FRAG_BODY = (
        b"\r\n\r\nstart\r\nline\n\nlone\rCR\r\n" + bytes(range(256)) + b"\r\n\r\n"
    )
    FRAG_SHAPES = ("crlf", "lf", "chunked", "huge")
    FRAG_MODES = ("whole", "bytes", "split")

    def frag_response(self, shape):
        body = self.FRAG_BODY
        nl = b"\n" if shape == "lf" else b"\r\n"
        head = [b"HTTP/1.1 200 OK", b"Content-Type: application/octet-stream"]
        if shape == "huge":
            head += [b"X-Pad-%03d: %s" % (i, b"p" * 60) for i in range(160)]
        if shape == "chunked":
            head.append(b"Transfer-Encoding: chunked")
            chunks, off = b"", 0
            for n in (1, 2, 3, 7, 64):
                chunks += b"%X\r\n" % n + body[off : off + n] + b"\r\n"
                off += n
            rest = body[off:]
            chunks += b"%x\r\n" % len(rest) + rest + b"\r\n"
            body = chunks + b"0\r\nX-Trailer: t\r\n\r\n"
        else:
            head.append(b"Content-Length: %d" % len(body))
        head.append(b"Connection: close")
        raw = nl.join(head) + nl + nl
        return (
            (raw, len(raw) - len(nl))
            if self.command == "HEAD"
            else (raw + body, len(raw) - len(nl))
        )

    def route_frag(self):
        name = urlsplit(self.path).path[len("/frag/") :]
        if name == "index.html":
            links = "".join(
                '\t<a href="%s-%s.bin">x</a>\n' % (s, m)
                for s in self.FRAG_SHAPES
                for m in self.FRAG_MODES
            )
            self.send_html(links)
            return
        shape, _, mode = name.partition("-")
        mode = mode[: -len(".bin")]
        if shape not in self.FRAG_SHAPES or mode not in self.FRAG_MODES:
            self.send_error(404)
            return
        raw, blank = self.frag_response(shape)
        self.close_connection = True
        try:
            if mode == "whole":
                self.wfile.write(raw)
            elif mode == "split":
                # the blank line's own newline arrives with the body
                self.wfile.write(raw[:blank])
                self.wfile.flush()
                time.sleep(0.3)
                self.wfile.write(raw[blank:])
            else:
                self.connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                # At most ~400 pauses, because a Windows sleep lasts ~15 ms.
                step = max(1, len(raw) // 400)
                for i in range(len(raw)):
                    self.wfile.write(raw[i : i + 1])
                    self.wfile.flush()
                    if i % step == 0:
                        time.sleep(0.0005)
            self.wfile.flush()
        except OSError:
            pass

    # A NUL inside a response header (RFC 9110 5.5) must drop the response.
    # Each file is (status line, header lines, body); a None status line sends
    # the body alone, as a server that answers without headers does.
    NULHDR_BODY = b"0123456789abcdef"
    NULHDR_OK = b"HTTP/1.1 200 OK"
    NULHDR_FILES = {
        "clean.bin": (NULHDR_OK, (b"Set-Cookie: good=1; Path=/",), NULHDR_BODY),
        "body-nul.bin": (NULHDR_OK, (), b"\0" * 16),
        "in-list.bin": (NULHDR_OK, (b"Content-Length: 16\0, 8",), NULHDR_BODY),
        "ends-block.bin": (
            NULHDR_OK,
            (b"Content-Length: 16\0", b"Content-Length: 8"),
            NULHDR_BODY,
        ),
        "cookie.bin": (
            NULHDR_OK,
            (b"Set-Cookie: nulcookie=1; Path=/", b"X-Pad: a\0b"),
            NULHDR_BODY,
        ),
        "status.bin": (b"HTTP/1.1 200 OK\0junk", (), NULHDR_BODY),
        "bare.html": (None, (), b"<html><body>bare-ok\0x</body></html>\n\n"),
    }

    def route_nulhdr_index(self):
        self.send_html(
            "".join('<a href="%s">%s</a>\n' % (n, n) for n in self.NULHDR_FILES)
        )

    def route_nulhdr_file(self):
        status, lines, body = self.NULHDR_FILES[self.path.rsplit("/", 1)[1]]
        self.close_connection = True
        head = b""
        if status is not None:
            head = status + b"\r\nContent-Type: application/octet-stream\r\n"
            if not any(line.startswith(b"Content-Length:") for line in lines):
                head += b"Content-Length: %d\r\n" % len(body)
            head += b"".join(line + b"\r\n" for line in lines)
            head += b"Connection: close\r\n\r\n"
        try:
            self.wfile.write(head)
            if self.command != "HEAD":
                self.wfile.write(body)
            self.wfile.flush()
        except OSError:
            pass

    def route_ut(self):
        path = urlsplit(self.path).path
        page = UT_PAGES.get(path)
        if page is not None:
            page = page.replace(b"@UT@", b"ut.invalid:%d" % self.server.server_port)
            ctype = UT_TYPES.get(os.path.splitext(path)[1], "text/html")
            self.send_raw(page, ctype)
        elif unquote_to_bytes(path) not in UT_LEAVES:
            self.send_error(404)
        elif path.endswith(".gif"):
            self.send_raw(b"GIF89a" + path.encode(), "image/gif")
        else:
            self.send_raw(
                b"<html><body>I love caf\xc3\xa9!</body></html>\n", "text/html"
            )

    # "//host:port" links, which keep the page's scheme unless a base names
    # one, and lose the port only when it is that scheme's default (#2726).
    def route_protorel_index(self):
        link = "//127.0.0.1:%d/protorel/a.html" % self.server.server_port
        self.send_raw(
            (
                '<html><body><a href="%s">a</a>'
                '<a href="//127.0.0.1:443/skip/s.html">s</a>'
                '<a href="//127.0.0.1:80/skip/k.html">k</a>'
                '<a href="base.html">base</a><a href="relbase.html">rb</a>'
                '<a href="rootbase.html">ro</a><a href="twobase.html">tw</a>'
                "</body></html>" % link
            ).encode(),
            "text/html",
        )

    def route_protorel_base(self):
        self.send_raw(
            b'<html><head><base href="http://127.0.0.1:1/x/"></head><body>'
            b'<a href="//127.0.0.1:80/skip/b.html">b</a></body></html>',
            "text/html",
        )

    # a relative base, and a base after another
    def route_protorel_relbase(self):
        self.send_raw(
            b'<html><head><base href="sub/"></head><body>'
            b'<a href="//127.0.0.1:80/skip/r1.html">r1</a></body></html>',
            "text/html",
        )

    def route_protorel_rootbase(self):
        self.send_raw(
            b'<html><head><base href="/"></head><body>'
            b'<a href="//127.0.0.1:80/skip/r2.html">r2</a></body></html>',
            "text/html",
        )

    def route_protorel_twobase(self):
        self.send_raw(
            b'<html><head><base href="//127.0.0.1:80/skip/">'
            b'<base href="http://127.0.0.1:1/x/"></head><body>'
            b'<a href="r3.html">r3</a></body></html>',
            "text/html",
        )

    def route_protorel_a(self):
        self.send_raw(b"<html><body>PROTOREL-TARGET</body></html>", "text/html")

    ROUTES = {
        "/protorel/index.html": route_protorel_index,
        "/protorel/a.html": route_protorel_a,
        "/protorel/base.html": route_protorel_base,
        "/protorel/relbase.html": route_protorel_relbase,
        "/protorel/rootbase.html": route_protorel_rootbase,
        "/protorel/twobase.html": route_protorel_twobase,
        "/nulhdr/index.html": route_nulhdr_index,
        "/nulhdr/clean.bin": route_nulhdr_file,
        "/nulhdr/in-list.bin": route_nulhdr_file,
        "/nulhdr/ends-block.bin": route_nulhdr_file,
        "/nulhdr/body-nul.bin": route_nulhdr_file,
        "/nulhdr/cookie.bin": route_nulhdr_file,
        "/nulhdr/status.bin": route_nulhdr_file,
        "/nulhdr/bare.html": route_nulhdr_file,
        "/sfmark.html": route_singlefile_mark,
        "/warc100/index.html": route_warc100_index,
        "/warc100/interim.html": route_warc100_interim,
        "/warc100/plain.html": route_warc100_plain,
        "/warc100/normal.html": route_warc100_normal,
        "/interim/index.html": route_interim_index,
        "/interim/chunked.html": route_interim_page,
        "/interim/plain-chunked.html": route_interim_page,
        "/interim/empty.html": route_interim_page,
        "/interim/plain-empty.html": route_interim_page,
        "/interim/sized.html": route_interim_page,
        "/interim/plain-sized.html": route_interim_page,
        "/interim/gzipped.html": route_interim_page,
        "/interim/plain-gzipped.html": route_interim_page,
        "/resumechunked/index.html": route_resume_chunked_index,
        "/resumechunked/file.bin": route_resume_chunked,
        "/resumechunked/whole.bin": route_resume_chunked_whole,
        "/codedfail/index.html": route_codedfail_index,
        "/codedfail/notes.txt": route_codedfail_notes,
        "/stale/index.html": route_stale_index,
        "/stale/nm.m3u": route_stale_notmodified,
        "/unsaved/index.html": route_unsaved_index,
        "/unsaved/emptygz.m3u": route_unsaved_emptygz,
        "/unsaved/overlong.m3u": route_unsaved_overlong,
        "/unsaved/overlong.bin": route_unsaved_overlong_bin,
        "/cookies/entrance.php": route_entrance,
        "/cookies/second.php": route_second,
        "/cookies/third.php": route_third,
        "/cookies/forget.php": route_cookies_forget,
        "/gated/index.php": route_gated_index,
        "/gated/secret.php": route_gated_secret,
        "/robots.txt": route_robots,
        "/reqheaders/echo.txt": route_reqheaders,
        "/sitemapdir/index.xml": route_sitemap_index,
        "/sitemapdir/dupindex.xml": route_sitemap_dupindex,
        "/sitemap.xml": route_sitemap_index,
        "/sitemapdir/pages.xml.gz": route_sitemap_pages,
        "/sitemapdir/start.html": route_sitemap_start,
        "/sitemapdir/orphan1.html": route_sitemap_orphan1,
        "/sitemapdir/orphan2.html": route_sitemap_orphan2,
        "/sitemapdir/deep1.html": route_sitemap_deep1,
        "/sitemapdir/gatedindex.xml": route_sitemap_gatedindex,
        "/sitemapdir/filtered.xml": route_sitemap_filtered,
        "/sitemapdir/gated.html": route_sitemap_gated,
        "/sitemapdir/moved.xml": route_sitemap_moved,
        "/sitemapmove/offhost.xml": route_sitemapmove_offhost,
        "/sitemapmove/start.html": route_sitemapmove_start,
        "/sitemapmove/link.html": route_sitemapmove_link,
        "/sitemapmove/kept.zip": route_sitemapmove_kept,
        "/sitemapmove/www.xml": route_sitemapmove_www,
        "/sitemapmove/real.xml": route_sitemapmove_real,
        "/sitemapmove/frommap.html": route_sitemapmove_frommap,
        "/sitemapmove/x.png": route_sitemapmove_png,
        "/sitemapmove/retry.xml": route_sitemapmove_retry,
        "/sitemapmove/dropped.zip": route_sitemapmove_dropped,
        "/sitemapmove/start2.html": route_sitemapmove_start2,
        "/sitemapmove/slow.html": route_sitemapmove_slow,
        "/sitemapmove/start3.html": route_sitemapmove_start3,
        "/sitemapmove/direct.zip": route_sitemapmove_direct,
        "/sitemapmove/start4.html": route_sitemapmove_start4,
        "/sitemapmove/slowpage.html": route_sitemapmove_slowpage,
        "/sitemapslash/start.html": route_sitemapslash_start,
        "/sitemapslash/pg": route_sitemapslash_pg,
        "/sitemapslash/pg/": route_sitemapslash_dir,
        "/sitemapdir/flaky.xml": route_sitemap_flaky,
        "/sitemapdir/retried.html": route_sitemap_retried,
        "/scopesitemap.xml": route_sitemap_scope,
        "/deep/dir/start.html": route_sitemap_deepstart,
        "/deep/dir/below.html": route_sitemap_below,
        "/elsewhere/updir.html": route_sitemap_updir,
        "/warcgz/index.html": route_warcgz_index,
        "/warcgz/page.html": route_warcgz_page,
        "/warcgz/data.bin": route_warcgz_data,
        "/warcgz/big.bin": route_warcgz_big,
        "/warcgz/big.html": route_warcgz_big_html,
        "/warcgz/packed.gz": route_warcgz_packed,
        "/warcgz/missing.html": route_warcgz_missing,
        "/warcgz/empty.html": route_warcgz_empty,
        "/warcgz/huge.bin": route_warcgz_huge_bin,
        "/warcgz/huge.html": route_warcgz_huge_html,
        "/codec/index.html": route_codec_index,
        "/codec/br.html": route_codec_br,
        "/codec/zstd.html": route_codec_zstd,
        "/codec/junk.html": route_codec_junk,
        "/codec/bad.html": route_codec_bad,
        "/codec/bin.dat": route_codec_bin,
        "/codec/ae.html": route_codec_ae,
        "/changes/index.html": route_changes_index,
        "/changes/stable.html": route_changes_stable,
        "/changes/moved.html": route_changes_moved,
        "/changes/stable.bin": route_changes_stable_bin,
        "/changes/moved.bin": route_changes_moved_bin,
        "/changes/doomed.html": route_changes_doomed,
        "/changes/fresh.html": route_changes_fresh,
        "/changes/redir.html": route_changes_redir,
        "/changes/redirtarget.html": route_changes_redirtarget,
        "/changes/flaky.bin": route_changes_flaky,
        "/changes/coded.bin": route_changes_coded,
        "/changes/sized.html": route_changes_sized,
        "/changes/sizedredir.html": route_changes_sizedredir,
        "/changes/" + SIZED_SHORT: route_changes_sizedtarget,
        "/changes/" + SIZED_LONG: route_changes_sizedtarget,
        "/changes/codedstable.bin": route_changes_coded_stable,
        "/changes/transient.html": route_changes_transient,
        "/changes/reset.bin": route_changes_reset,
        "/changes2/index.html": route_changes2_index,
        "/changes2/stable2.bin": route_changes2_stable,
        "/changes2/ticker2.bin": route_changes2_ticker,
        "/upcodec/index.html": route_upcodec_index,
        "/upcodec/mem.html": route_upcodec_mem,
        "/upcodec/disk.bin": route_upcodec_disk,
        "/upcodec/unsup.html": route_upcodec_unsup,
        "/upcodec/fresh.html": route_upcodec_fresh,
        "/upcodec/freshdisk.bin": route_upcodec_freshdisk,
        "/uptrunc/index.html": route_uptrunc_index,
        "/uptrunc/page.html": route_uptrunc_page,
        "/uptrunc/file.bin": route_uptrunc_file,
        "/uptrunc/stay.html": route_uptrunc_stay,
        "/uptruncbin/index.html": route_uptruncbin_index,
        "/uptruncbin/file.bin": route_uptruncbin_file,
        "/uptruncbin/stay.html": route_uptruncbin_stay,
        "/uptruncbin/gone.html": route_uptruncbin_gone,
        "/keep/index.html": route_keep_index,
        "/keep/page.html": route_keep_page,
        "/keep/data.bin": route_keep_data,
        "/keep/err.bin": route_keep_err,
        "/keep/stay.bin": route_keep_stay,
        "/diskfull/index.html": route_diskfull_index,
        "/diskfull/big.bin": route_diskfull_big,
        "/diskfull/tiny.bin": route_diskfull_tiny,
        "/diskfull/smallindex.html": route_diskfull_smallindex,
        "/diskfull/small.html": route_diskfull_small,
        "/diskfull/midindex.html": route_diskfull_midindex,
        "/diskfull/mid.bin": route_diskfull_mid,
        "/diskfull/chunkedindex.html": route_diskfull_chunkedindex,
        "/diskfull/chunked.bin": route_diskfull_chunked,
        "/diskfull/stallindex.html": route_diskfull_stallindex,
        "/diskfull/stall.bin": route_diskfull_stall,
        "/diskfull/splitindex.html": route_diskfull_splitindex,
        "/diskfull/split.bin": route_diskfull_split,
        "/diskfull/splitsmallindex.html": route_diskfull_splitsmallindex,
        "/diskfull/splitsmall.bin": route_diskfull_splitsmall,
        "/diskfull/splitchunkedindex.html": route_diskfull_splitchunkedindex,
        "/diskfull/splitchunked.bin": route_diskfull_splitchunked,
        "/diskfull/noclenindex.html": route_diskfull_noclenindex,
        "/diskfull/noclen.bin": route_diskfull_noclen,
        "/diskfull/gzindex.html": route_diskfull_gzindex,
        "/diskfull/gzbadindex.html": route_diskfull_gzbadindex,
        "/diskfull/gz.bin": route_diskfull_gz,
        "/diskfull/gzbad.bin": route_diskfull_gzbad,
        "/diskfull/gzpage.html": route_diskfull_gzpage,
        "/hubfail/index.html": route_hubfail_index,
        "/hubfail/hub.html": route_hubfail_hub,
        "/hubfail/child1.html": route_hubfail_child,
        "/hubfail/child2.html": route_hubfail_child,
        "/hubfail/leaf.html": route_hubfail_leaf,
        "/hubfail/gone.html": route_hubfail_gone,
        "/hubfail/missing.html": route_hubfail_missing,
        "/hubfail/dead.bin": route_hubfail_dead,
        "/hubfail/dead.html": route_hubfail_dead,
        "/gzfail/index.html": route_gzfail_index,
        "/gzfail/gzhub.html": route_gzfail_hub,
        "/gzfail/gzchild.html": route_gzfail_child,
        "/gzfail/gzgone.html": route_gzfail_gone,
        "/errfail/index.html": route_errfail_index,
        "/errfail/errhub.html": route_errfail_hub,
        "/errfail/errchild.html": route_errfail_child,
        "/errfail/errgone.html": route_errfail_gone,
        "/bigfail/index.html": route_bigfail_index,
        "/bigfail/bighub.html": route_bigfail_hub,
        "/bigfail/bigchild.html": route_bigfail_child,
        "/bigfail/biggone.html": route_bigfail_gone,
        "/gzbin/index.html": route_gzbin_index,
        "/gzbin/data.bin": route_gzbin_data,
        "/gzbin/gone.html": route_gzbin_gone,
        "/bigbin/index.html": route_bigbin_index,
        "/bigbin/data.bin": route_bigbin_data,
        "/bigbin/stream.bin": route_bigbin_stream,
        "/bigbin/switch": route_bigbin_switch,
        "/bigbin/bingone.html": route_bigbin_gone,
        "/redirfail/index.html": route_redirfail_index,
        "/redirfail/rhub.html": route_redirfail_hub,
        "/redirfail/rtarget.html": route_redirfail_target,
        "/redirfail/rchild.html": route_redirfail_child,
        "/redirfail/rgone.html": route_redirfail_gone,
        "/ctxcap/index.html": route_ctxcap_index,
        "/ctxcap/a.gif": route_ctxcap_image,
        "/ctxcap/b.gif": route_ctxcap_image,
        "/ctxcap/c.gif": route_ctxcap_image,
        "/ctxcap/moved/a.gif": route_ctxcap_moved,
        "/ctxcap/moved/b.gif": route_ctxcap_moved,
        "/ctxcap/moved/c.gif": route_ctxcap_moved,
        "/twicefail/index.html": route_twicefail_index,
        "/twicefail/thub.html": route_twicefail_hub,
        "/twicefail/talt.html": route_twicefail_alt,
        "/twicefail/tchild.html": route_twicefail_child,
        "/binfail/index.html": route_binfail_index,
        "/binfail/binblob.bin": route_binfail_blob,
        "/binfail/bingone.html": route_binfail_gone,
        "/locfail/index.html": route_locfail_index,
        "/locfail/locblob.bin": route_locfail_blob,
        "/locfail/locgone.html": route_locfail_gone,
        "/dynfail/index.html": route_dynfail_index,
        "/dynfail/dynhub.php": route_dynfail_hub,
        "/dynfail/dynchild.html": route_dynfail_child,
        "/dynfail/dyngone.html": route_dynfail_gone,
        "/ranged/asset.bin": route_ranged_asset,
        "/diskcopy/cut/data.bin": route_diskcopy_cut,
        "/diskcopy/cut/get.php": route_diskcopy_cutzip,
        "/diskcopy/m/get.php": route_diskcopy_otherzip,
        "/diskcopy/cutonce.bin": route_diskcopy_cutonce,
        "/diskcopy/u206/asset.bin": route_diskcopy_u206,
        "/diskcopy/owncut.bin": route_uptrunc_file,
        "/diskcopy/gzip/data": route_diskcopy_gzip,
        "/diskcopy/r/cutonce.bin": route_diskcopy_moved,
        "/diskcopy/a/x.bin": route_diskcopy_splice,
        "/diskcopy/b/x.bin": route_diskcopy_splice,
        "/diskcopy/c/x.bin": route_diskcopy_splice,
        "/diskcopy/h/x.bin": route_diskcopy_splice,
        "/diskcopy/n304/x.bin": route_diskcopy_splice,
        "/diskcopy/lm/x.bin": route_diskcopy_splice,
        "/ranged/asset.gif": route_ranged_gif,
        "/ranged/bare": route_ranged_bare,
        "/u16resume/u16.css": route_u16resume_u16,
        "/u16resume/u8.css": route_u16resume_u8,
        "/u16resume/zero.css": route_u16resume_zero,
        "/u16resume/bad.css": route_u16resume_bad,
        "/leftover/index.html": route_leftover_index,
        "/leftover/whole.png": route_leftover_theirs,
        "/leftover/short.png": route_leftover_theirs,
        "/leftover/none.png": route_leftover_theirs,
        "/leftover/done.png": route_leftover_theirs,
        "/leftover/gone.png": route_leftover_theirs,
        "/leftover/flaky.png": route_leftover_theirs,
        "/leftover/dropy.png": route_leftover_theirs,
        "/leftover/cutt.png": route_leftover_theirs,
        "/leftover/cutc.png": route_leftover_theirs,
        "/leftover/nocut.png": route_leftover_theirs,
        "/leftover/c581.png": route_leftover_c581,
        "/leftover/ours-whole.png": route_leftover_ours,
        "/leftover/ours-short.png": route_leftover_ours,
        "/leftover/ours-none.png": route_leftover_ours,
        "/leftover/ours-done.png": route_leftover_ours,
        "/leftover/ours-flaky.png": route_leftover_ours,
        "/leftover/ours-dropy.png": route_leftover_ours,
        "/leftover/ours-cutt.png": route_leftover_ours,
        "/leftover/ours-cutc.png": route_leftover_ours,
        "/leftover/ours-nocut.png": route_leftover_ours,
        "/leftover/ours-plain.png": route_leftover_ours,
        "/ownredir/index.html": route_ownredir_index,
        "/ownredir/upd.png": route_ownredir_source,
        "/ownredir/updz.png": route_ownredir_source,
        "/ownredir/ours-upd.png": route_ownredir_target,
        "/ownredir/ours-updz.png": route_ownredir_target,
        "/leftover/upd.html": route_leftover_updindex,
        "/leftover/updctl.png": route_leftover_upd,
        "/leftover/upd.png": route_leftover_upd,
        "/leftover/upd404.png": route_leftover_upd,
        "/leftover/updmov.png": route_leftover_upd,
        "/leftover/ours-upd.png": route_leftover_ours,
        "/leftover/ours-upd404.png": route_leftover_ours,
        "/leftover/ours-updmov.png": route_leftover_upd,
        "/leftover/upd2.png": route_leftover_upd,
        "/leftover/updmid.png": route_leftover_upd,
        "/leftover/ours-upd2.png": route_leftover_ours,
        "/types/index.html": route_types_index,
        "/types/control.php": route_types,
        "/types/photo.png": route_types,
        "/types/doc.pdf": route_types,
        "/types/notype.png": route_types,
        "/types/notype.pdf": route_types,
        "/types/emptyct.png": route_types,
        "/types/lie.png": route_types,
        "/types/wrongtype.jpg": route_types,
        "/types/bigtype.jpg": route_types,
        "/types/mutant.jpg": route_types_mutant,
        "/types/packed.jpg": route_types_packed,
        "/types/report.pdf": route_types,
        "/types/page.htm": route_types,
        "/types/script.js": route_types,
        "/types/style.css": route_types,
        "/types/data.json": route_types,
        "/types/gen.php": route_types,
        "/intl/index.html": route_intl_index,
        "/intl/" + INTL_NAME: route_intl_page,
        "/watchdog/stall": route_watchdog_stall,
        "/resume/index.html": route_resume_index,
        "/resume/blob.txt": route_resume,
        "/resume304/index.html": route_resume304_index,
        "/resume304/blob.bin": route_resume304,
        "/stopresume/index.html": route_stopresume_index,
        "/stopresume/blob.bin": route_stopresume,
        "/overlap/index.html": route_overlap_index,
        "/overlap/flaky.bin": route_overlap,
        "/overlap/full.bin": route_overlap_full,
        "/crange206/index.html": route_crange206_index,
        "/crange206/blob.bin": route_crange206,
        "/crange206mem/index.html": route_crange206mem_index,
        "/crange206mem/blob.bin": route_crange206mem,
        "/resume206/index.html": route_resume206_index,
        "/resume206/blob.bin": route_resume206,
        "/resume206loop/index.html": route_resume206loop_index,
        "/resume206rm/index.html": route_resume206rm_index,
        "/resume206rm/clip.rm": route_resume206rm,
        "/resume206rmx/index.html": route_resume206rm_index,
        "/resume206rmx/clip.rm": route_resume206rm,
        "/resume206loop/blob.bin": route_resume206loop,
        "/alias206/index.html": route_alias206_index,
        "/alias206/Blob.bin": route_alias206_upper,
        "/alias206/blob.bin": route_alias206_lower,
        "/size/index.html": route_size_index,
        "/headprobe/index.html": route_headprobe_index,
        "/headprobe/big.php": route_headprobe_big,
        "/headprobe/cut.php": route_headprobe_cut,
        "/headprobe/moved.php": route_headprobe_moved,
        "/headprobe/small.php": route_headprobe_small,
        "/size/oversize.bin": route_size_oversize,
        "/chunked/index.html": route_chunked_index,
        "/chunked/page.html": route_chunked_page,
        "/chunktrunc/index.html": route_chunktrunc_index,
        "/chunktrunc/page.html": route_chunktrunc_page,
        "/chunktrunc/always.html": route_chunktrunc_always,
        "/chunktrunc/file.bin": route_chunktrunc_file,
        "/chunktrunc/always.bin": route_chunktrunc_alwaysbin,
        "/chunktrunc/stay.html": route_chunktrunc_stay,
        "/chunktrunc/hostile.html": route_chunktrunc_hostile,
        "/chunktrunc/huge.html": route_chunktrunc_huge,
        "/chunktrunc/reset.bin": route_chunktrunc_reset,
        "/chunktrail/index.html": route_chunktrail_index,
        "/chunktrail/one.html": route_chunktrail_one,
        "/chunktrail/many.html": route_chunktrail_many,
        "/chunktrail/none.html": route_chunktrail_none,
        "/chunktrail/huge.html": route_chunktrail_huge,
        "/chunktrail/bogus.html": route_chunktrail_bogus,
        "/chunktrail/eof.html": route_chunktrail_eof,
        "/chunktrail/file.bin": route_chunktrail_file,
        "/chunkoom/index.html": route_chunkoom_index,
        "/chunkoom/mem.html": route_chunkoom_mem,
        "/chunkoom/after.html": route_chunkoom_after,
        "/chunkcap/index.html": route_chunkcap_index,
        "/chunkcap/under.bin": route_chunkcap_under,
        "/chunkcap/plain.bin": route_chunkcap_plain,
        "/chunkcap/exact.bin": route_chunkcap_exact,
        "/chunkcap/over.bin": route_chunkcap_over,
        "/chunkcap/plainover.bin": route_chunkcap_plainover,
        "/chunkcap/flood.bin": route_chunkcap_flood,
        "/chunkcap/under.html": route_chunkcap_underhtml,
        "/chunkcap/over.html": route_chunkcap_overhtml,
        "/maxclose/index.html": route_maxclose_index,
        "/maxclose/under.html": route_maxclose_under,
        "/maxclose/exact.html": route_maxclose_exact,
        "/maxclose/over.html": route_maxclose_over,
        "/maxclose/held.html": route_maxclose_held,
        "/maxclose/sized.html": route_maxclose_sized,
        "/maxclose/under.bin": route_maxclose_under,
        "/maxclose/over.bin": route_maxclose_over,
        "/maxclose/moved.html": route_maxclose_moved,
        "/maxclose/movedsized.html": route_maxclose_moved_sized,
        "/maxclose/movedbig.html": route_maxclose_moved_big,
        "/maxclose/movedbigclose.html": route_maxclose_moved_big,
        "/maxclose/movedbigchunked.html": route_maxclose_moved_big,
        "/maxclose/created.bin": route_maxclose_status_big,
        "/maxclose/gone.html": route_maxclose_status_big,
        "/maxclose/resume.bin": route_maxclose_resume,
        "/maxclose/understated.bin": route_maxclose_understated,
        "/maxclose/mid.bin": route_maxclose_mid,
        "/maxclose/held.bin": route_maxclose_held,
        "/maxclose/heldchunked.bin": route_maxclose_heldchunked,
        "/errpage/index.html": route_errpage_index,
        "/errpage/good.html": route_errpage_good,
        "/errpage/missing.html": route_errpage_missing,
        "/errpage/empty.html": route_errpage_empty,
        "/nswap/swap.html": route_nswap_page,
        "/nswap/chain.html": route_nswap_page,
        "/nswap/dir.html": route_nswap_page,
        "/nswap/late.html": route_nswap_page,
        "/nswap/late2.html": route_nswap_page,
        "/nswap/stray.html": route_nswap_page,
        "/nswap/p": route_nswap_p,
        "/mime304/index.html": route_mime304_index,
        "/mime304/pic.gif": route_mime304_pic,
        "/mime304/page.html": route_mime304_page,
        "/jsredir/index.html": route_jsredir_index,
        "/jsredir/js/": route_jsredir_go,
        "/jsredir/vb/": route_jsredir_go,
        "/jsredir/data/": route_jsredir_go,
        "/jsredir/mail/": route_jsredir_go,
        "/jsredir/page/": route_jsredir_go,
        "/jsredir/file/": route_jsredir_go,
        "/jsredir/foo/": route_jsredir_go,
        "/jsredir/empty/": route_jsredir_go,
        "/jsredir/long/": route_jsredir_go,
        "/jsredir/login/": route_jsredir_go,
        "/jsredir/late.html": route_jsredir_late,
        "/jsredir/target.html": route_jsredir_target,
        "/mimechg/index.html": route_mimechg_index,
        "/mimechg/chg.php": route_mimechg_chg,
        "/mimegif/index.html": route_mimegif_index,
        "/mimegif/pic.php": route_mimegif_pic,
        "/mimeimg/index.html": route_mimeimg_index,
        "/mimeimg/x.png": route_mimeimg_file,
        "/mimeimg/s.js": route_mimeimg_file,
        "/mimeimg/d.pdf": route_mimeimg_file,
        "/mimex/index.html": route_mimex_index,
        "/mimex/blob.pdf": route_mimex_blob,
        "/mimex/real.html": route_mimex_real,
        "/cdispo/index.html": route_cdispo_index,
        "/cdispo/fetch.php": route_cdispo,
        "/cdispo/evil.php": route_cdispo,
        "/cdispo/typed.html": route_cdtype_index,
        "/cdispo/comments.htm": route_cdtype,
        "/cdispo/comments.bin": route_cdtype,
        "/cdispo/noext": route_cdtype,
        "/cdispo/sheet.html": route_cdtype,
        "/cdispo/bg.png": route_cdtype,
        "/cdispo/export.htm": route_cdtype,
        "/cdispo/export.bin": route_cdtype,
        "/cdispo/named.htm": route_cdtype,
        "/cdispo/pic.svg": route_cdtype,
        "/cdispo/pic.bin": route_cdtype,
        "/cdispo/plain.svg": route_cdtype,
        "/cdispo/svgseen.html": route_cdtype_target,
        "/cdispo/svgunseen.html": route_cdtype_target,
        "/cdispo/fromscript.html": route_cdtype_target,
        "/cdispo/seen.html": route_cdtype_target,
        "/cdispo/unseen.html": route_cdtype_target,
        "/hostalias/moved.html": route_hostalias_moved,
        "/hostalias/noext": route_hostalias_noext,
        "/hostalias/sitemap.xml": route_hostalias_sitemap,
        "/delayed/index.html": route_delayed_index,
        "/abortpurge/index.html": route_abortpurge_index,
        "/abortpurge/slow.html": route_abortpurge_slow,
        "/abortpurge/x0.html": route_abortpurge_leaf,
        "/abortpurge/x1.html": route_abortpurge_leaf,
        "/abortpurge/x2.html": route_abortpurge_leaf,
        "/abortpurge/x3.html": route_abortpurge_leaf,
        "/abortpurge/x4.html": route_abortpurge_leaf,
        "/abortpurge/x5.html": route_abortpurge_leaf,
        "/trickle/index.html": route_trickle_index,
        "/xssjob/": route_xssjob_index,
        "/xssjob/index.html": route_xssjob_index,
        "/trickle/p0.bin": route_trickle_page,
        "/trickle/short.bin": route_short_trickle,
        "/trickle/short2.bin": route_short_trickle,
        "/canceltwo/index.html": route_canceltwo_index,
        "/canceltwo/long.bin": route_trickle_page,
        "/canceltwo/short.bin": route_short_trickle,
        "/stoptype/held.bin": route_stoptype_held,
        "/stoptype/held.html": route_stoptype_held,
        "/stoptype/held.m3u": route_stoptype_held,
        "/dripcut/cut.bin": route_dripcut_bin,
        "/dripcut/always.bin": route_dripcut_always,
        "/dripcut/again.bin": route_dripcut_again,
        "/runslow/index.html": route_runslow_index,
        "/runslow/s0.bin": route_runslow_bin,
        "/runslow/s1.bin": route_runslow_bin,
        "/runslow/s2.bin": route_runslow_bin,
        "/runslow/s3.bin": route_runslow_bin,
        "/runslow/s4.bin": route_runslow_bin,
        "/runslow/s5.bin": route_runslow_bin,
        "/runslow/s6.bin": route_runslow_bin,
        "/runslow/s7.bin": route_runslow_bin,
        "/runslow/page.html": route_runslow_page,
        "/runretry/index.html": route_runretry_index,
        "/runretry/r.bin": route_runretry_bin,
        "/cancelfail/index.html": route_cancelfail_index,
        "/cancelfail/long.bin": route_trickle_page,
        "/cancelfail/next.html": route_cancelfail_next,
        "/cancelfail/cut.bin": route_cancelfail_cut,
        "/trickle/p1.bin": route_trickle_page,
        "/trickle/p2.bin": route_trickle_page,
        "/trickle/p3.bin": route_trickle_page,
        "/trickle/p4.bin": route_trickle_page,
        "/trickle/p5.bin": route_trickle_page,
        "/trickle/p6.bin": route_trickle_page,
        "/trickle/p7.bin": route_trickle_page,
        DEEPDIR + "/index.html": route_deeptrickle_index,
        DEEPDIR + "/p0.bin": route_trickle_page,
        DEEPDIR + "/p1.bin": route_trickle_page,
        "/dcancel/index.html": route_dcancel_index,
        "/dcap/index.html": route_dcap_index,
        "/dmove/index.html": route_dmove_index,
        "/dmove/p0.bin": route_dmove_page,
        "/dmove/p1.txt": route_dmove_other,
        "/dmovecut/index.html": route_dmove_index,
        "/dmovecut/p0.bin": route_dmovecut_page,
        "/dmovecut/p1.txt": route_dmove_other,
        "/stalepart/index.html": route_stalepart_index,
        "/stalepart/blob.bin": route_stalepart_blob,
        "/emptysniff/index.html": route_emptysniff_index,
        "/emptysniff/e.jpg": route_emptysniff_image,
        "/emptysniff/f.jpg": route_emptysniff_image,
        "/dhard/index.html": route_dhard_index,
        "/dhard/p0.bin": route_dhard_page,
        "/dcap/p0.bin": route_dcancel_page,
        "/dcap/p1.bin": route_dcancel_page,
        "/dcap/p2.bin": route_dcancel_page,
        "/dcap/p3.bin": route_dcancel_page,
        "/dcap/p4.bin": route_dcancel_page,
        "/dcap/p5.bin": route_dcancel_page,
        "/dcap/p6.bin": route_dcancel_page,
        "/dcap/p7.bin": route_dcancel_page,
        "/dcancel/p0.bin": route_dcancel_page,
        "/dcancel/p1.bin": route_dcancel_page,
        "/dcancel/p2.bin": route_dcancel_page,
        "/dcancel/p3.bin": route_dcancel_page,
        "/dcancel/p4.bin": route_dcancel_page,
        "/dcancel/p5.bin": route_dcancel_page,
        "/dcancel/p6.bin": route_dcancel_page,
        "/dcancel/p7.bin": route_dcancel_page,
        "/bigfiles/index.html": route_bigfiles_index,
        "/bigfiles/p0.bin": route_bigfile,
        "/bigfiles/p1.bin": route_bigfile,
        "/bigfiles/p2.bin": route_bigfile,
        "/bigfiles/p3.bin": route_bigfile,
        "/bigfiles/p4.bin": route_bigfile,
        "/bigfiles/p5.bin": route_bigfile,
        "/bigfiles/p6.bin": route_bigfile,
        "/bigfiles/p7.bin": route_bigfile,
        "/dupcl/index.html": route_dupcl_index,
        "/dupcl/same.bin": route_dupcl_file,
        "/dupcl/list.bin": route_dupcl_file,
        "/dupcl/differ.bin": route_dupcl_file,
        "/dupcl/differ-list.bin": route_dupcl_file,
        "/dupcl/gap.bin": route_dupcl_file,
        "/dupcl/long.bin": route_dupcl_file,
        "/dupcl/continue.bin": route_dupcl_file,
        "/slowprobe/index.html": route_bigfiles_index,
        "/slowprobe/p0.bin": route_slowprobe_page,
        "/slowprobe/p1.bin": route_slowprobe_page,
        "/slowprobe/p2.bin": route_slowprobe_page,
        "/slowprobe/p3.bin": route_slowprobe_page,
        "/slowprobe/p4.bin": route_slowprobe_page,
        "/slowprobe/p5.bin": route_slowprobe_page,
        "/slowprobe/p6.bin": route_slowprobe_page,
        "/slowprobe/p7.bin": route_slowprobe_page,
        "/bigtrickle/index.html": route_bigtrickle_index,
        "/bigtrickle/p0.bin": route_bigfile,
        "/bigtrickle/p1.bin": route_trickle_page,
        "/bigtrickle/p2.bin": route_trickle_page,
        "/bigtrickle/p3.bin": route_trickle_page,
        "/bigtrunc/index.html": route_bigtrunc_index,
        "/bigtrunc/fast.bin": route_bigfile,
        "/bigtrunc/slow.bin": route_bigtrunc_slow,
        "/typeprobe/index.html": route_typeprobe_index,
        "/typeprobe/go.php": route_typeprobe_go,
        "/typeprobe/page.html": route_typeprobe_page,
        "/typeprobe/secret/s.html": route_typeprobe_page,
        "/delayed/noloc.php": route_delayed_noloc,
        "/delayed/selfloop.php": route_delayed_selfloop,
        "/delayed/redir.php": route_delayed_redir,
        "/delayed/real.pdf": route_delayed_realpdf,
        "/delayed/notype.bin": route_delayed_notype,
        "/delayed/empty.php": route_delayed_empty,
        "/delayed/slow": route_delayed_slow,
        "/delayed/blob": route_delayed_blob,
        "/delayed/chain1.php": route_delayed_chain,
        "/delayed/chain2.php": route_delayed_chain,
        "/delayed/chain3.php": route_delayed_chain,
        "/delayed/chain4.php": route_delayed_chain,
        "/delayed/chain5.php": route_delayed_chain,
        "/delayed/chain6.php": route_delayed_chain,
        "/delayed/chain7.php": route_delayed_chain,
        "/delayed/chain8.php": route_delayed_chain,
        "/delayed/chain9.php": route_delayed_chain,
        "/cookiewall/index.html": route_cookiewall_index,
        "/cookiewall/wall.php": route_cookiewall_wall,
        "/cookiewall2/index.html": route_cookiewall2_index,
        "/cookiewall2/wall.html": route_cookiewall2_wall,
        "/cookiereplay/index.html": route_cookiereplay_index,
        "/cookiereplay/a.php": route_cookiereplay_a,
        "/cookiewall3/index.html": route_cookiewall3_index,
        "/cookiewall3/wall.php": route_cookiewall3_wall,
        "/cookiewall4/index.html": route_cookiewall4_index,
        "/cookiewall4/wall.php": route_cookiewall4_wall,
        "/cookiewall5/index.html": route_cookiewall5_index,
        "/cookiewall5/wall.php": route_cookiewall5_wall,
        "/manycookies/index.html": route_manycookies_index,
        "/manycookies/gate.html": route_manycookies_gate,
        "/rooturi.html": route_rooturi_index,
        "/rooturi-go.php": route_rooturi_go,
        "/rooturi-tab.php": route_rooturi_tab,
        "/redir/index.html": route_redir_index,
        "/redir/amp.html": route_redir_amp,
        "/redir/amptarget.php": route_redir_amptarget,
        "/redir/ent.html": route_redir_amp,
        "/redir/enttarget.php": route_redir_amptarget,
        "/redir/quote.html": route_redir_amp,
        "/redir/quotetarget.php": route_redir_amptarget,
        "/redir/go.php": route_redir_go,
        "/redir/target.html": route_redir_target,
        "/hops/r1": route_hops,
        "/hops/tolocal.html": route_hops,
        "/hops/tolocalnobots.html": route_hops,
        "/hops/tolocalmap": route_hops,
        "/hops/tolocalmap2": route_hops,
        "/hops/r2": route_hops,
        "/hops/pic.gif": route_hops,
        "/hops/old.html": route_hops,
        "/hops/abs.html": route_hops,
        "/hops/up.html": route_hops,
        "/hops/self.html": route_hops,
        "/hops/tolocalok.html": route_hops,
        "/hops/tolocal.php": route_hops,
        "/hops/tolocal2.php": route_hops,
        "/hops/tonobots.php": route_hops,
        "/hops/toblocked.php": route_hops,
        "/hops/away.php": route_hops,
        "/hops/toprivate": route_hops,
        "/hops/toprivate.html": route_hops,
        "/hops/turn.html": route_hops_turn,
        "/hops/spoof.html": route_hops_spoof,
        "/hops/heavy": route_hops_heavy,
        "/cssparen/index.html": route_cssparen_index,
        "/cssparen/bg (2).png": route_cssparen_png,
        "/cssparen/tile (3).png": route_cssparen_png,
        "/cssparen/ent (4).png": route_cssparen_png,
        "/cssparen/apos.png": route_cssparen_png,
        "/cssparen/it's.png": route_cssparen_png,
        "/bigm3u/index.html": route_bigm3u_index,
        "/bigm3u/list.ram": route_bigm3u_list,
        "/bigm3u/song.mp3": route_bigm3u_song,
        "/bigm3u/zero.ram": route_bigm3u_zero,
        "/lmram/index.html": route_lmram_index,
        "/lmram/clip.ra": route_lmram_clip,
        "/lmram/list.ram": route_lmram_list,
        "/lmram/empty.ram": route_lmram_empty,
        "/lmram/wide.ram": route_lmram_wide,
        "/lmram/rwide.ram": route_lmram_rwide,
        "/lmram/rlist.dat": route_lmram_rlist,
        "/lmram/rlist.m3u": route_lmram_rlist,
        "/lmram/page.html": route_lmram_page,
        "/lmram/big.rm": route_lmram_big_rm,
        "/lmram/notes.txt": route_lmram_notes,
        "/lmram/song.mp3": route_bigm3u_song,
        "/lmram/wide.cgi": route_bigm3u_song,
        "/binram/index.html": route_binram_index,
        "/binram/clip.ra": route_binram_clip,
        "/binram/clip.bin": route_binram_copy,
        "/longcsp/index.html": route_longcsp_index,
        "/longcsp/page.html": route_longcsp_page,
        "/longloc/index.html": route_longloc_index,
        "/longloc/go.php": route_longloc_go,
        "/longloc/target.html": route_longloc_target,
        "/cidloc/index.html": route_cidloc_index,
        "/cidloc/go.html": route_cidloc_go,
        "/cidloc/target.html": route_cidloc_target,
        "/proxyloc/index.html": route_proxyloc_index,
        "/proxyloc/go.php": route_proxyloc_go,
        PROXYLOC_TARGET: route_proxyloc_target,
        "/shortloc/index.html": route_shortloc_index,
        "/shortloc/go.php": route_shortloc_go,
        "/shortloc/target.html": route_shortloc_target,
        "/bakname/index.html": route_bakname_index,
        "/bakname/a.bin": route_bakname_main,
        "/bakname/hts-tmp/a.bin.bak": route_bakname_sibling,
        "/tmpspace/index.html": route_tmpspace_index,
        "/tmpspace/a.bin": route_bakname_main,
        "/tmpspace/hts-tmp /a.bin.bak": route_bakname_sibling,
        "/mini304/index.html": route_mini304_index,
        "/mini304/page.html": route_mini304_page,
        "/challenge/blocked.html": route_challenge_blocked,
        "/challenge/plain.html": route_challenge_plain,
        "/challenge/invalue.html": route_challenge_invalue,
        "/challenge/folded.html": route_challenge_folded,
        "/challenge/ok.html": route_challenge_ok,
        "/errmask/index.html": route_errmask_index,
        "/errmask/keep.dat": route_errmask_keep,
        "/errmask/empty.dat": route_errmask_empty,
        "/maxrecv/index.html": route_maxrecv_index,
        "/maxrecv/r0.bin": route_maxrecv_404,
        "/maxrecv/r1.bin": route_maxrecv_404,
        "/maxrecv/r2.bin": route_maxrecv_404,
        "/maxrecv/r3.bin": route_maxrecv_404,
        "/maxrecv/r4.bin": route_maxrecv_404,
        "/maxrecv/r5.bin": route_maxrecv_404,
        "/maxrecv/r6.bin": route_maxrecv_404,
        "/maxrecv/r7.bin": route_maxrecv_404,
        "/maxrecv/r8.bin": route_maxrecv_404,
        "/maxrecv/r9.bin": route_maxrecv_404,
        "/maxrecv/r10.bin": route_maxrecv_404,
        "/maxrecv/r11.bin": route_maxrecv_404,
        "/maxrecv/r12.bin": route_maxrecv_404,
        "/maxrecv/r13.bin": route_maxrecv_404,
        "/maxrecv/r14.bin": route_maxrecv_404,
        "/maxrecv/r15.bin": route_maxrecv_404,
        "/namedrift/index.html": route_namedrift_index,
        "/namedrift/page.php": route_namedrift_page,
        "/namedrift/kid.html": route_namedrift_kid,
        "/namedrift/stale.html": route_namedrift_stale,
        "/collide/index.html": route_collide_index,
        "/collide/dupe.php": route_collide_php,
        "/collide/dupe.html": route_collide_html,
        "/nocachefail/index.html": route_nocachefail_index,
        "/nocachefail/nhub.html": route_nocachefail_hub,
        "/nocachefail/nkid.html": route_nocachefail_kid,
        "/nocacheblob/index.html": route_nocacheblob_index,
        "/nocacheblob/blob.html": route_nocacheblob_blob,
        "/nocacheblob/bgone.html": route_nocacheblob_gone,
    }

    # --- /big/ seeded pseudo-site ------------------------------------------

    def big_send(self, body, ctype, code=200, extra=()):
        if code == 200 and self.headers.get("If-Modified-Since") == BIG_LASTMOD:
            self.send_response(304)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        self.send_response(code)
        if code == 200:
            self.send_header("Last-Modified", BIG_LASTMOD)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        for name, value in extra:
            self.send_header(name, value)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def big_error(self, code, reason):
        body = big_html("error", "<p>%d</p>%s" % (code, HOME))
        self.big_send(body, "text/html", code=code, extra=[("X-Reason", reason)])

    def route_big(self):
        split = urlsplit(self.path)
        path = unquote(split.path)
        port = self.server.server_address[1]
        if path in BIG_REDIRECTS:
            code, location = BIG_REDIRECTS[path]
            self.send_response(code)
            self.send_header("Location", location)
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif path == "/big/index.html":
            self.big_send(big_index(port), "text/html")
        elif path in BIG_SIMPLE_PAGES:
            body = big_html(path, "<p>%s</p>%s" % (BIG_SIMPLE_PAGES[path], HOME))
            if path == "/big/f1/gzok.html":
                self.big_send(
                    gzip.compress(body, mtime=0),
                    "text/html",
                    extra=[("Content-Encoding", "gzip")],
                )
            elif path == "/big/f1/gzid.html":
                # Plain body mislabeled as gzip: identity fallback keeps it (#47)
                self.big_send(
                    body,
                    "text/html",
                    extra=[("Content-Encoding", "gzip")],
                )
            else:
                self.big_send(body, "text/html")
        elif path == "/big/f1/list.html":
            # Pagination: distinct content per query string.
            body = big_html("list", "<p>listing %s</p>%s" % (split.query or "1", HOME))
            self.big_send(body, "text/html")
        elif path == "/big/f6/based.html":
            self.big_send(
                big_html(
                    "based",
                    '<base href="http://127.0.0.1:%d/big/f6/sub/">'
                    '<a href="leaf.html">leaf</a>' % port,
                ),
                "text/html",
            )
        elif path == "/big/f7/frames.html":
            self.big_send(
                b'<html><frameset cols="50%,50%"><frame src="fa.html">'
                b'<frame src="fb.html"><noframes><body><a href="fn.html">fn</a>'
                b"</body></noframes></frameset></html>",
                "text/html",
            )
        elif path == "/big/f9/café.html":
            self.big_send(big_html("cafe", "<p>cafe</p>%s" % HOME), "text/html")
        elif path == "/big/f9/latin1.html":
            self.big_send(
                b"<html><body><p>caf\xe9 latin</p></body></html>",
                "text/html; charset=ISO-8859-1",
            )
        elif path == "/big/f9/metaonly.html":
            self.big_send(
                '<html><head><meta charset="utf-8"></head>'
                "<body><p>café meta</p></body></html>".encode(),
                "text/html",
            )
        elif path == "/big/f9/bom.html":
            self.big_send(
                b"\xef\xbb\xbf" + big_html("bom", "<p>bom</p>%s" % HOME), "text/html"
            )
        elif path == "/big/f10/empty.html":
            self.big_send(b"", "text/html")
        elif path == "/big/f12/rss.xml":
            self.big_send(_big_rss(port), "text/xml")
        elif path == "/big/f12/atom.xml":
            self.big_send(_big_atom(port), "application/xml")
        elif path == "/big/f12/sitemap.xml":
            self.big_send(_big_sitemap(port), "text/xml")
        elif path.startswith("/big/p/"):
            try:
                n = int(path[len("/big/p/") : -len(".html")])
            except ValueError:
                n = -1
            if 0 <= n < BIG_PAGES and path.endswith(".html"):
                self.big_send(big_page(n, port), "text/html")
            else:
                self.big_error(404, "no such page")
        elif path.startswith("/big/a/") or path.startswith("/big/x/"):
            name = path[len("/big/a/") :]
            if path.startswith("/big/a/") and name in BIG_TEXT_ASSETS:
                text, ctype = BIG_TEXT_ASSETS[name]
                self.big_send(text.encode(), ctype)
            elif name.endswith(".html"):
                # Decoy targets 200 so a parser leak becomes a mirror file.
                self.big_send(big_html(name, "<p>%s</p>" % name), "text/html")
            else:
                ext = name.rsplit(".", 1)[-1]
                ctype = BIG_CTYPES.get(ext, "application/octet-stream")
                self.big_send(big_asset(name), ctype)
        elif path in BIG_DOWNLOADS:
            ext, cdispo = BIG_DOWNLOADS[path]
            extra = [("Content-Disposition", cdispo)] if cdispo else []
            self.big_send(
                big_asset(path[len("/big/") :] + "." + ext),
                BIG_CTYPES[ext],
                extra=extra,
            )
        elif path == "/big/e/404.html":
            self.big_error(404, "Not Found")
        elif path == "/big/e/410.html":
            self.big_error(410, "Gone")
        elif path == "/big/e/500.html":
            self.big_error(500, "Server Error")
        elif path == "/big/e/gztrunc.html":
            # Half a gzip stream, honest Content-Length: decode fails, and the
            # missing Last-Modified keeps it the one uncacheable resource.
            full = gzip.compress(big_html("gz", "x" * 3000), mtime=0)
            body = full[: len(full) // 2]
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Encoding", "gzip")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(body)
        else:
            self.big_error(404, "no such big path")

    # --- dispatch ----------------------------------------------------------

    def reject_fragment(self):
        # Strict server: a '#' in the request-target is the client failing to
        # drop a fragment (#204). RFC 3986 forbids it on the wire; answer 400.
        if "#" in self.path:
            self.send_response(400, "Bad Request")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return True
        return False

    def dispatch(self):
        self._set_cookies = []
        # a leading "//" is a path, as parse_request reads it since gh-87389
        if self.path.startswith("//"):
            self.path = "/" + self.path.lstrip("/")
        path = urlsplit(self.path).path
        if path.startswith("/big/"):
            self.route_big()
            return True
        if path.startswith("/bigerror/"):
            # Big enough that a run saving nothing is not rolled back.
            body = b"x" * 40000
            self.send_response(404)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return True
        if path.startswith("/filelink/"):
            self.route_filelink()
            return True
        if path.startswith("/typeflip/"):
            self.route_typeflip()
            return True
        if path.startswith("/redirtype/"):
            self.route_redirtype(path)
            return True
        if path.startswith("/skipadd/"):
            self.route_skipadd(path)
            return True
        if path.startswith("/foreign/"):
            self.route_foreign()
            return True
        if path.startswith("/asset/"):
            self.route_asset()
            return True
        if path.startswith(("/keepalive/", "/kalist/")):
            self.route_keepalive(path)
            return True
        if path.startswith("/confine/"):
            self.route_confine(path)
            return True
        if path.startswith("/badpartial/"):
            self.route_badpartial(path)
            return True
        if path.startswith("/oversize/"):
            if path == "/oversize/index.html":
                self.route_oversize_index()
            else:
                self.route_oversize_page(path)
            return True
        if path.startswith("/telist/"):
            self.route_telist(path)
            return True
        if path.startswith("/tecode/"):
            self.route_tecode(path)
            return True
        if path.startswith("/teclose/"):
            self.route_teclose(path)
            return True
        if path.startswith("/fetchmeta/"):
            self.route_fetchmeta()
            return True
        if path.startswith("/ownedjar/"):
            self.route_ownedjar(path)
            return True
        if path.startswith("/webfont/"):
            self.route_webfont()
            return True
        if path.startswith("/ctpurge/"):
            self.route_ctpurge()
            return True
        if path.startswith("/charsetmark/"):
            self.route_charsetmark()
            return True
        if path.startswith("/jsmime/"):
            self.route_jsmime()
            return True
        if path.startswith("/jsguess/"):
            self.route_jsguess()
            return True
        if path.startswith("/jsopen/"):
            self.route_jsopen()
            return True
        if path.startswith("/jsorphan/"):
            self.route_jsorphan()
            return True
        if path.startswith("/jsreuse/"):
            self.route_jsreuse()
            return True
        if path.startswith("/jsmore/"):
            self.route_jsmore()
            return True
        if path.startswith("/jsslash/"):
            self.route_jsslash()
            return True
        if path.startswith("/feedmime/"):
            self.route_feedmime()
            return True
        if path.startswith("/xmlbase/"):
            self.route_xmlbase()
            return True
        if path.startswith("/NOBOTS/"):
            self.route_nobots_upper()
            return True
        if path.startswith("/latency/"):
            self.route_latency()
            return True
        if path.startswith("/bp/"):
            self.route_bp()
            return True
        if path.startswith("/statperiod/"):
            self.route_statperiod()
            return True
        if path.startswith(("/unicode-links/", "/parsing/", "/overflow/")):
            self.route_ut()
            return True
        if path.startswith("/footer/"):
            self.route_footer()
            return True
        if path.startswith("/charset/"):
            self.route_charset()
            return True
        if path.startswith("/basicauth/"):
            self.route_basicauth()
            return True
        if path.startswith("/guestauth/"):
            self.route_guestauth()
            return True
        if path.startswith("/loginmoved/"):
            self.route_loginmoved()
            return True
        if path.startswith("/loginscope/"):
            self.route_loginscope()
            return True
        if path.startswith("/charref/"):
            self.route_charref()
            return True
        if path.startswith("/titleenc/"):
            self.route_titleenc()
            return True
        if path.startswith("/frag/"):
            self.route_frag()
            return True
        if path.startswith("/playlistmime/"):
            self.route_playlistmime()
            return True
        if path.startswith("/nullist/"):
            self.route_nullist()
            return True
        if path.startswith("/aliasloop/"):
            self.route_aliasloop()
            return True
        # Match percent-encoded paths (accented #157 route) by their decoded form.
        handler = self.ROUTES.get(path) or self.ROUTES.get(unquote(path))
        if handler is None:
            if re.fullmatch(r"/sitemapdir/chain\d+\.xml", path):
                handler = type(self).route_sitemap_chain
            elif re.fullmatch(r"/sitemapdir/cap\d+\.xml", path, re.IGNORECASE):
                handler = type(self).route_sitemap_capset
            elif re.fullmatch(r"/sitemapdir/cap\d+\.html", path):
                handler = type(self).route_sitemap_cappage
            elif path.startswith("/xssjob/"):
                # Whatever the engine made of the metacharacters, the job trickles.
                handler = type(self).route_trickle_page
        if handler is not None:
            handler(self)
            return True
        return False

    # A proxy is sent the absolute form, so this server can stand in for one.
    def origin_form(self):
        m = re.match(r"https?://[^/]*(/.*)?$", self.path)
        if m:
            self.path = m.group(1) or "/"
            return
        # an ftp:// URL through this server as a proxy: served from the root
        m = re.match(r"ftp://([^/@]*@)?[^/]*(/.*)?$", self.path)
        if m:
            self.path = m.group(2) or "/"
            sys.stderr.write(
                "PROXY-FTP %s login=%s\n"
                % (urlsplit(self.path).path, "yes" if m.group(1) else "no")
            )
            sys.stderr.flush()

    def do_GET(self):
        self.origin_form()
        # On arrival, so a test can tell which paths a login reached.
        if self.headers.get("Authorization"):
            sys.stderr.write("LOGIN-SENT-TO %s\n" % urlsplit(self.path).path)
            sys.stderr.flush()
        if urlsplit(self.path).path == "/robots.txt":
            sys.stderr.write(
                "ROBOTS-GET %s login=%s\n"
                % (
                    self.headers.get("Host"),
                    "yes" if self.headers.get("Authorization") else "no",
                )
            )
            sys.stderr.flush()
        # Before reject_fragment(), so an unescaped '#' still shows up recorded.
        if self.path.startswith("/charref/"):
            self.record_charref()
        if self.reject_fragment():
            return
        if not self.dispatch():
            super().do_GET()

    def do_HEAD(self):
        self.origin_form()
        if self.reject_fragment():
            return
        if not self.dispatch():
            super().do_HEAD()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", required=True, help="docroot for static files")
    parser.add_argument("--bind", default="127.0.0.1", help="bind address")
    parser.add_argument("--port", type=int, default=0, help="port (default: any)")
    parser.add_argument("--tls", action="store_true", help="serve HTTPS")
    parser.add_argument("--cert", help="TLS certificate (PEM)")
    parser.add_argument("--key", help="TLS private key (PEM)")
    parser.add_argument(
        "--mptcp", action="store_true", help="listen with Multipath TCP"
    )
    parser.add_argument(
        "--hold", help="also bind this address on the port, unlistened, so it refuses"
    )
    args = parser.parse_args()

    root = os.path.abspath(args.root)

    def factory(*a, **kw):
        return Handler(*a, directory=root, **kw)

    # macOS/BSD drop SYNs when the listen backlog overflows (Linux is lenient);
    # raise it from Python's default 5 so a busy -c8 crawl can't lose fetches.
    class BacklogHTTPServer(ThreadingHTTPServer):
        request_queue_size = 128

        # Skip the getfqdn() reverse lookup stock server_bind() does for the
        # unread server_name: it stalls 35s on macOS (#870).
        def server_bind(self):
            socketserver.TCPServer.server_bind(self)
            self.server_name, self.server_port = self.server_address[:2]

    if ":" in args.bind:  # an IPv6 literal
        BacklogHTTPServer.address_family = socket.AF_INET6
    # An MPTCP listener is what lets a client negotiate multipath instead of
    # being silently fallen back to TCP, so a test can tell the two apart.
    httpd = BacklogHTTPServer(
        (args.bind, args.port), factory, bind_and_activate=not args.mptcp
    )
    held = None
    for _ in range(50 if args.hold else 0):
        held = socket.socket(socket.AF_INET6 if ":" in args.hold else socket.AF_INET)
        try:
            held.bind((args.hold, httpd.server_address[1]))
            break
        except OSError:  # the port is taken there, so try another
            held.close()
            held = None
            httpd.server_close()
            httpd = BacklogHTTPServer((args.bind, 0), factory)
    if args.hold and held is None:
        sys.exit(f"no port free on both {args.bind} and {args.hold}")
    if args.mptcp:
        httpd.socket.close()
        httpd.socket = socket.socket(
            httpd.address_family, socket.SOCK_STREAM, socket.IPPROTO_MPTCP
        )
        httpd.server_bind()
        httpd.server_activate()

    if args.tls:
        import ssl

        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(certfile=args.cert, keyfile=args.key)
        httpd.socket = ctx.wrap_socket(httpd.socket, server_side=True)

    port = httpd.socket.getsockname()[1]
    # Keep the port line the launcher parses LF: Windows would emit \r\n.
    sys.stdout.reconfigure(newline="\n")
    print(f"PORT {port}", flush=True)

    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
