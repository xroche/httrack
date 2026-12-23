#!/usr/bin/env python3
"""Browser-faithful tag reader: the WHATWG HTML tokenizer (section 13.2.5).

tokenize(src) takes a str whose code points are the page bytes (decode with
latin-1, so an index is a byte offset) and returns tokens:

  Tag:     kind 'start' or 'end', name, attrs, self_closing, span
  Comment: kind 'comment', data, span
  Doctype: kind 'doctype', data, span
Text is whatever lies between token spans.

Attr: name, value (decoded), vspan (raw value bytes, quotes excluded),
quote ('"', "'", '' unquoted, None when the attribute has no value), nspan.

The tree builder's only effect modelled here is the switch to RCDATA,
RAWTEXT, script data or PLAINTEXT after a start tag in the HTML namespace,
with scripting enabled (so noscript is RAWTEXT, as in Chrome). Foreign
content (svg, math), where these switches do not happen, is not modelled.

Run as a script on a file to print its tokens.
"""

import html.entities
import sys
from dataclasses import dataclass, field

# 13.2.5.73 Named character reference state: the named character table
NAMED = html.entities.html5
NAMED_MAX = max(len(k) for k in NAMED)

# 13.2.6.4.7 "in body": start tags that switch the tokenizer
RCDATA_TAGS = {"title", "textarea"}
RAWTEXT_TAGS = {"style", "xmp", "iframe", "noembed", "noframes", "noscript"}

# "chrome": WHATWG with scripting on. "mirror": httrack's deliberate
# deviations K1-K4: noscript, noframes and noembed content is markup, a
# comment with no end left closes at the first '>', and a start tag cut by
# EOF outside a quote is kept. Also Q5: a NUL byte is a space.
PROFILES = ("chrome", "mirror")
MIRROR_MARKUP = {"noscript", "noframes", "noembed"}

WS = "\t\n\f "  # ASCII whitespace after CR normalization
ALPHA = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
DIGITS = "0123456789"
HEX = DIGITS + "abcdefABCDEF"
ALNUM = ALPHA + DIGITS

# 13.2.5.80 Numeric character reference end state: the C1 replacement table
C1 = {
    0x80: 0x20AC, 0x82: 0x201A, 0x83: 0x0192, 0x84: 0x201E, 0x85: 0x2026,
    0x86: 0x2020, 0x87: 0x2021, 0x88: 0x02C6, 0x89: 0x2030, 0x8A: 0x0160,
    0x8B: 0x2039, 0x8C: 0x0152, 0x8E: 0x017D, 0x91: 0x2018, 0x92: 0x2019,
    0x93: 0x201C, 0x94: 0x201D, 0x95: 0x2022, 0x96: 0x2013, 0x97: 0x2014,
    0x98: 0x02DC, 0x99: 0x2122, 0x9A: 0x0161, 0x9B: 0x203A, 0x9C: 0x0153,
    0x9E: 0x017E, 0x9F: 0x0178,
}  # fmt: skip


@dataclass
class Attr:
    name: str
    value: str = ""
    vspan: tuple = None
    quote: str = None
    nspan: tuple = None


@dataclass
class Token:
    kind: str
    name: str = ""
    attrs: list = field(default_factory=list)
    self_closing: bool = False
    span: tuple = None
    data: str = ""
    dups: list = field(default_factory=list)

    def get(self, name):
        for a in self.attrs:
            if a.name == name:
                return a
        return None


def _lower(c):
    return chr(ord(c) + 32) if "A" <= c <= "Z" else c


class Tokenizer:
    def __init__(self, src, profile="chrome"):
        if profile not in PROFILES:
            raise ValueError("unknown profile %r" % profile)
        self.mirror = profile == "mirror"
        self.rawtext = RAWTEXT_TAGS - MIRROR_MARKUP if self.mirror else RAWTEXT_TAGS
        if self.mirror:
            src = src.replace("\0", " ")
        # 13.2.3.5 Preprocessing the input stream: CR LF and CR become LF
        n, pos = [], []
        i = 0
        while i < len(src):
            c = src[i]
            pos.append(i)
            if c == "\r":
                n.append("\n")
                i += 2 if src[i + 1 : i + 2] == "\n" else 1
            else:
                n.append(c)
                i += 1
        pos.append(len(src))
        self.s = "".join(n)
        self.pos = pos
        self.tokens = []

    def raw(self, a, b):
        return (self.pos[a], self.pos[b])

    # --- 13.2.5.72 Character reference state, for attribute values ---
    def charref(self, i):
        """Read a reference at s[i] == '&' in an attribute value.
        Return (text, next index)."""
        s = self.s
        j = i + 1
        c = s[j : j + 1]
        if c and c in ALNUM:
            # 13.2.5.73 Named character reference state
            for L in range(min(NAMED_MAX, len(s) - j), 0, -1):
                k = s[j : j + L]
                if k in NAMED:
                    nxt = s[j + L : j + L + 1]
                    # historical rule: no ';', then '=' or alnum keeps it as written
                    if not k.endswith(";") and nxt and (nxt == "=" or nxt in ALNUM):
                        return s[i : j + L], j + L
                    return NAMED[k], j + L
            # 13.2.5.74 Ambiguous ampersand state: the text stays as written
            return "&", j
        if c == "#":
            # 13.2.5.75 Numeric character reference state
            j += 1
            base, digs = 10, DIGITS
            if s[j : j + 1] in ("x", "X"):
                base, digs = 16, HEX
                j += 1
            k = j
            while k < len(s) and s[k] in digs:
                k += 1
            if k == j:
                # 13.2.5.76/77 absence of digits: flush, reconsume
                return s[i:j], j
            code = int(s[j:k], base)
            if s[k : k + 1] == ";":
                k += 1
            # 13.2.5.80 Numeric character reference end state
            if code == 0 or code > 0x10FFFF or 0xD800 <= code <= 0xDFFF:
                code = 0xFFFD
            elif code in C1:
                code = C1[code]
            return chr(code), k
        return "&", j

    def eof(self, lt):
        # eof-in-tag: the unfinished tag is dropped with the rest
        return (Token("eof", span=self.raw(lt, len(self.s))), len(self.s))

    def cut(self, tok, lt, in_quote):
        """EOF inside a tag. Chrome drops it; the mirror profile keeps a
        start tag cut outside a quoted value (K4)."""
        if self.mirror and not in_quote and tok.kind == "start":
            tok.span = self.raw(lt, len(self.s))
            return (tok, len(self.s))
        return self.eof(lt)

    def emit(self, tok):
        self.tokens.append(tok)

    def run(self):
        s = self.s
        n = len(s)
        i = 0
        state = "data"
        last_start = None  # for "appropriate end tag token"
        while i < n:
            if state == "data":
                # 13.2.5.1 Data state
                j = s.find("<", i)
                if j < 0:
                    break
                i = j
                r = self.tag_open(i)
                if r is None:
                    i += 1
                    continue
                tok, i = r
                self.emit(tok)
                if tok.kind == "start":
                    last_start = tok.name
                    if tok.name in RCDATA_TAGS:
                        state = "rcdata"
                    elif tok.name in self.rawtext:
                        state = "rawtext"
                    elif tok.name == "script":
                        state = "script"
                    elif tok.name == "plaintext":
                        break  # 13.2.5.5 PLAINTEXT state: text to EOF
            elif state in ("rcdata", "rawtext"):
                # 13.2.5.2 RCDATA / 13.2.5.3 RAWTEXT state: only the
                # appropriate end tag leaves (13.2.5.9-14)
                r = self.find_end_tag(i, last_start)
                if r is None:
                    break
                tok, i = r
                self.emit(tok)
                state = "data"
            elif state == "script":
                r = self.script_data(i, last_start)
                if r is None:
                    break
                tok, i = r
                self.emit(tok)
                state = "data"
        return self.tokens

    # --- 13.2.5.9-11 / 12-14 less-than, end tag open, end tag name ---
    def end_tag_here(self, i, want):
        """At s[i] == '<': is this '</want' followed by ws, '/' or '>'?
        Return the index after the name, or None."""
        s = self.s
        if s[i + 1 : i + 2] != "/":
            return None
        j = i + 2
        k = j
        while k < len(s) and s[k] in ALPHA:
            k += 1
        if k == j or "".join(map(_lower, s[j:k])) != want:
            return None
        if k < len(s) and (s[k] in WS or s[k] in "/>"):
            return k
        return None  # EOF or another char: the text stays text

    def find_end_tag(self, i, want):
        s = self.s
        while True:
            j = s.find("<", i)
            if j < 0:
                return None
            k = self.end_tag_here(j, want)
            if k is not None:
                return self.finish_tag(j, k, "end", want)
            i = j + 1

    # --- 13.2.5.4 Script data state and its escape states (15-31) ---
    def script_data(self, i, want):
        s = self.s
        n = len(s)
        st = "script"
        while i < n:
            c = s[i]
            if st == "script":
                if c == "<":
                    k = self.end_tag_here(i, want)
                    if k is not None:
                        return self.finish_tag(i, k, "end", want)
                    # 13.2.5.18 Script data escape start state
                    if s.startswith("<!--", i):
                        st = "escaped_dashdash"
                        i += 4
                        continue
                i += 1
            elif st in ("escaped", "escaped_dash", "escaped_dashdash"):
                # 13.2.5.20-22 Script data escaped (dash, dash dash) states
                if c == "-":
                    st = {"escaped": "escaped_dash"}.get(st, "escaped_dashdash")
                    i += 1
                elif c == "<":
                    k = self.end_tag_here(i, want)
                    if k is not None:
                        return self.finish_tag(i, k, "end", want)
                    # 13.2.5.23/26 Script data double escape start state
                    m = self.double_escape(i + 1)
                    if m is not None:
                        st, i = "dbl", m
                    else:
                        st, i = "escaped", i + 1
                elif c == ">" and st == "escaped_dashdash":
                    st, i = "script", i + 1
                else:
                    st, i = "escaped", i + 1
            else:
                # 13.2.5.27-29 Script data double escaped (dash, dash dash)
                if c == "-":
                    st = {"dbl": "dbl_dash"}.get(st, "dbl_dashdash")
                    i += 1
                elif c == "<":
                    # 13.2.5.30/31 double escape end: '</script' + ws / >
                    m = self.double_escape(i + 2) if s[i + 1 : i + 2] == "/" else None
                    if m is not None:
                        st, i = "escaped", m
                    else:
                        st, i = "dbl", i + 1
                elif c == ">" and st == "dbl_dashdash":
                    st, i = "script", i + 1
                else:
                    st, i = "dbl", i + 1
        return None

    def double_escape(self, j):
        """At s[j]: 'script' (any case) then ws, '/' or '>'? Return the
        index of that terminator, which the escaped state then reads."""
        s = self.s
        k = j
        while k < len(s) and s[k] in ALPHA:
            k += 1
        if (
            "".join(map(_lower, s[j:k])) == "script"
            and k < len(s)
            and (s[k] in WS or s[k] in "/>")
        ):
            return k
        return None

    # --- 13.2.5.6 Tag open state ---
    def tag_open(self, i):
        """At s[i] == '<' in the data state. Return (token, next) or None
        when the '<' is text; token is None at EOF inside a tag."""
        s = self.s
        c = s[i + 1 : i + 2]
        if c == "!":
            return self.markup_decl(i)
        if c == "/":
            # 13.2.5.7 End tag open state
            d = s[i + 2 : i + 3]
            if d and d in ALPHA:
                return self.tag_name(i, i + 2, "end")
            if d == ">":
                # missing-end-tag-name: '</>' is dropped
                return (Token("ignored", span=self.raw(i, i + 3)), i + 3)
            if d == "":
                return None  # '</' at EOF is text
            return self.bogus_comment(i, i + 2)
        if c and c in ALPHA:
            return self.tag_name(i, i + 1, "start")
        if c == "?":
            return self.bogus_comment(i, i + 1)
        return None

    # --- 13.2.5.8 Tag name state ---
    def tag_name(self, lt, j, kind):
        s = self.s
        k = j
        name = []
        while k < len(s):
            c = s[k]
            if c in WS or c in "/>":
                break
            name.append("�" if c == "\0" else _lower(c))
            k += 1
        if k >= len(s):
            return self.cut(Token(kind, name="".join(name)), lt, False)
        return self.finish_tag(lt, k, kind, "".join(name))

    def finish_tag(self, lt, k, kind, name):
        """Read attributes from s[k] (after the tag name) to the '>'."""
        s = self.s
        n = len(s)
        tok = Token(kind, name=name)
        seen = set()
        i = k
        while True:
            # 13.2.5.32 Before attribute name state
            while i < n and s[i] in WS:
                i += 1
            if i >= n:
                return self.cut(tok, lt, False)
            c = s[i]
            if c == "/":
                # 13.2.5.40 Self-closing start tag state
                if s[i + 1 : i + 2] == ">":
                    tok.self_closing = True
                    tok.span = self.raw(lt, i + 2)
                    return (tok, i + 2)
                if i + 1 >= n:
                    return self.cut(tok, lt, False)
                i += 1  # reconsume in before attribute name
                continue
            if c == ">":
                tok.span = self.raw(lt, i + 1)
                return (tok, i + 1)
            # 13.2.5.33 Attribute name state ('=' first is part of the name)
            ns = i
            name = []
            if c == "=":
                name.append("=")
                i += 1
            while i < n and not (s[i] in WS or s[i] in "/>="):
                c = s[i]
                name.append("�" if c == "\0" else _lower(c))
                i += 1
            a = Attr("".join(name), nspan=self.raw(ns, i))
            # leaving the attribute name state: a duplicate is dropped
            if a.name in seen:
                tok.dups.append(a)
            else:
                seen.add(a.name)
                tok.attrs.append(a)
            # 13.2.5.34 After attribute name state
            while i < n and s[i] in WS:
                i += 1
            if i >= n:
                return self.cut(tok, lt, False)
            if s[i] != "=":
                continue  # '/', '>' or a new attribute name
            i += 1
            # 13.2.5.35 Before attribute value state
            while i < n and s[i] in WS:
                i += 1
            if i >= n:
                return self.cut(tok, lt, False)
            c = s[i]
            if c == ">":
                # missing-attribute-value: '>' ends the tag, the value is empty
                a.value, a.vspan, a.quote = "", self.raw(i, i), ""
                continue
            if c in "\"'":
                # 13.2.5.36/37 Attribute value (double/single-quoted) state
                q = c
                i += 1
                vs = i
                val = []
                while i < n and s[i] != q:
                    if s[i] == "&":
                        t, i = self.charref(i)
                        val.append(t)
                    else:
                        val.append("�" if s[i] == "\0" else s[i])
                        i += 1
                if i >= n:
                    return self.cut(tok, lt, True)
                a.value, a.vspan, a.quote = "".join(val), self.raw(vs, i), q
                i += 1
                # 13.2.5.39 After attribute value (quoted) state
                if i >= n:
                    return self.cut(tok, lt, False)
                # ws, '/' and '>' as expected; anything else starts a new
                # attribute name (missing-whitespace-between-attributes)
                continue
            # 13.2.5.38 Attribute value (unquoted) state
            vs = i
            val = []
            while i < n and not (s[i] in WS or s[i] == ">"):
                if s[i] == "&":
                    t, i = self.charref(i)
                    val.append(t)
                else:
                    val.append("�" if s[i] == "\0" else s[i])
                    i += 1
            a.value, a.vspan, a.quote = "".join(val), self.raw(vs, i), ""
            if i >= n:
                return self.cut(tok, lt, False)

    # --- 13.2.5.41 Bogus comment state ---
    def bogus_comment(self, lt, j):
        s = self.s
        e = s.find(">", j)
        if e < 0:
            data = s[j:]
            return (
                Token(
                    "comment", data=data.replace("\0", "�"), span=self.raw(lt, len(s))
                ),
                len(s),
            )
        return (Token("comment", data=s[j:e].replace("\0", "�"),
                      span=self.raw(lt, e + 1)), e + 1)  # fmt: skip

    # --- 13.2.5.42 Markup declaration open state ---
    def markup_decl(self, lt):
        s = self.s
        j = lt + 2
        if s.startswith("--", j):
            return self.comment(lt, j + 2)
        if s[j : j + 7].lower() == "doctype":
            # 13.2.5.53 DOCTYPE states: every path ends at the next '>'
            e = s.find(">", j)
            e = len(s) if e < 0 else e + 1
            return (Token("doctype", data=s[j + 7 : e - 1],
                          span=self.raw(lt, e)), e)  # fmt: skip
        # '[CDATA[' outside foreign content is a bogus comment too
        return self.bogus_comment(lt, j)

    # --- 13.2.5.43-52 Comment start ... comment end bang states ---
    def comment(self, lt, j):
        s = self.s
        n = len(s)
        # 13.2.5.43/44 Comment start (dash) state: '<!-->' and '<!--->'
        if s[j : j + 1] == ">":
            return (Token("comment", span=self.raw(lt, j + 1)), j + 1)
        if s[j : j + 2] == "->":
            return (Token("comment", span=self.raw(lt, j + 2)), j + 2)
        if self.mirror and "-->" not in s[j:] and "--!>" not in s[j:]:
            # K3 (httrack GT_ENDS_COMMENT): no end left, the first '>' ends it
            e = s.find(">", j)
            if e >= 0:
                return (Token("comment", data=s[j:e].replace("\0", "\ufffd"),
                              span=self.raw(lt, e + 1)), e + 1)  # fmt: skip
        i = j
        while i < n:
            # 13.2.5.51 Comment end state on '-->', 13.2.5.52 on '--!>'
            if s.startswith("-->", i):
                return (Token("comment", data=s[j:i].replace("\0", "�"),
                              span=self.raw(lt, i + 3)), i + 3)  # fmt: skip
            if s.startswith("--!>", i):
                return (Token("comment", data=s[j:i].replace("\0", "�"),
                              span=self.raw(lt, i + 4)), i + 4)  # fmt: skip
            i += 1
        # 13.2.5.45 eof-in-comment: emit what was read
        data = s[j:]
        for t in ("--!", "--", "-"):
            if data.endswith(t):
                data = data[: -len(t)]
                break
        return (Token("comment", data=data.replace("\0", "�"),
                      span=self.raw(lt, len(s))), n)  # fmt: skip


def tokenize(src, profile="chrome"):
    """Tokens of SRC (a str holding one byte per code point).
    PROFILE is "chrome" (WHATWG) or "mirror" (see PROFILES)."""
    return Tokenizer(src, profile).run()


def tokenize_bytes(b, profile="chrome"):
    return tokenize(b.decode("latin-1"), profile)


def text_runs(src, toks):
    """(start, end) raw spans of the text between tokens."""
    out, p = [], 0
    for t in toks:
        if t.span[0] > p:
            out.append((p, t.span[0]))
        p = t.span[1]
    if p < len(src):
        out.append((p, len(src)))
    return out


def show(tok):
    if tok.kind in ("start", "end"):
        at = " ".join(
            "%s=%s%r" % (a.name, a.quote or "", a.value) if a.quote is not None
            else a.name
            for a in tok.attrs
        )  # fmt: skip
        return "<%s%s%s%s>" % (
            "/" if tok.kind == "end" else "",
            tok.name,
            " " + at if at else "",
            "/" if tok.self_closing else "",
        )
    return "<%s %r>" % (tok.kind, tok.data)


if __name__ == "__main__":
    data = (
        open(sys.argv[1], "rb").read() if len(sys.argv) > 1 else sys.stdin.buffer.read()
    )
    for t in tokenize_bytes(data):
        print(t.span, show(t))
