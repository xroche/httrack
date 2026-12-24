#!/usr/bin/env python3
"""Compare the tag reader (src/htstag.c) with the WHATWG oracle (tagtok.py).

  tag-read-diff.py random --httrack BIN [--seed S] [--count N]
  tag-read-diff.py corpus [--html5lib DIR] [--cases FILE]... > CASES
  tag-read-diff.py check CASES

random feeds N generated inputs to `httrack -#test=tag-dump` and compares
each line with the oracle's. corpus writes the case file that
`-#test=tag-read` reads: html5lib-tests tokenizer inputs and the lines of
each FILE (one input per line, py:EXPR for a Python literal), each followed
by the oracle's tokens. check proves a case file still holds the oracle's
tokens.

The oracle runs with the "mirror" profile, plus the reader's rule for a cut
tag: it is kept, without the attribute that the input end touches.

tests/01_engine-tag-read-oracle.test runs check and random. The C self-test
also compares the reader with html5lib-tests' own expected tokens, written
by tools/html5lib-tag-cases.py, so the oracle is not its only reference.
"""

import argparse
import ast
import glob
import json
import os
import random
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tagtok  # noqa: E402

RAW_WS = "\t\n\f\r "
MAX_CASE = 4096  # longer inputs test speed, which the corpus does not
QUOTES = {"": "=", '"': '="', "'": "='"}


class Mirror(tagtok.Tokenizer):
    """The mirror profile, keeping every tag the input end cuts."""

    def __init__(self, src):
        super().__init__(src, "mirror")

    def cut(self, tok, lt, in_quote):
        tok.cut, tok.in_quote = True, in_quote
        tok.span = self.raw(lt, len(self.s))
        return (tok, len(self.s))


def touches_end(src, a, in_quote):
    """Did the input end cut attribute a before it was whole?"""
    if in_quote:
        return True
    if a.quote is None:
        return src[a.nspan[1] :].strip(RAW_WS) in ("", "=")
    return a.quote == "" and a.vspan[1] == len(src)


def expect(src):
    """The tokens of src (one char per byte) as -#test=tag-dump prints them."""
    src = src.replace("\0", " ")  # as the mirror profile reads it
    out = []
    for t in Mirror(src).run():
        a, b = t.span
        cut = getattr(t, "cut", False)
        if t.kind in ("start", "end"):
            ns = a + (1 if t.kind == "start" else 2)
            ne = ns
            while ne < len(src) and src[ne] not in RAW_WS + "/>":
                ne += 1
            line = "%s%d-%d n%d-%d" % (t.kind[0].upper(), a, b, ns, ne)
            line += " /" if t.self_closing else ""
            line += " cut" if cut else ""
            if t.kind == "start":
                attrs = sorted(t.attrs + t.dups, key=lambda x: x.nspan)
                if cut and attrs and touches_end(src, attrs[-1], t.in_quote):
                    attrs.pop()
                for x in attrs:
                    line += " @%d-%d" % x.nspan
                    if x.quote is not None:
                        line += "%s%d-%d" % ((QUOTES[x.quote],) + x.vspan)
        else:
            kind = "C" if src.startswith("<!--", a) else "D"
            line = "%s%d-%d" % (kind, a, b)
            line += "" if src[a:b].endswith(">") else " cut"
        out.append(line)
    return "; ".join(out)


def escape(src):
    out = []
    for c in src:
        o = ord(c)
        if c == "\\":
            out.append("\\\\")
        elif c in "\t\n\r\f\v\0":
            out.append("\\" + "tnrfv0"["\t\n\r\f\v\0".index(c)])
        elif o < 0x20 or o >= 0x7F:
            out.append("\\x%02x" % o)
        else:
            out.append(c)
    return "".join(out)


# The bytes and words the reader's states turn on.
ALPHABET = (
    ["<", ">", "/", "=", '"', "'", " ", "\t", "\n", "\r", "\f", "\v", "\0"]
    + ["a", "B", "x", "-", "!", "?", "3", "&", "\x80", "\xe9"]
    + ["href", "src", "<a", "</a", "<!--", "-->", "--!>", "<!", "<?", "</"]
    + ["<!DOCTYPE", "<![CDATA[", "<script", "</script", "<SCRIPT>", "<title>"]
    + ["</title>", "<textarea>", "<style>", "</style", "<xmp>", "<iframe>"]
    + ["<noscript>", "<plaintext>", "-->", "\r\n", "<img/", "<a href="]
)


def generate(rnd):
    n = rnd.randint(1, 48)
    return "".join(rnd.choice(ALPHABET) for _ in range(n))


def dump(httrack, inputs):
    """Run -#test=tag-dump over inputs, one output line each."""
    with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False) as f:
        f.write("".join(escape(s) + "\n" for s in inputs))
        path = f.name
    try:
        r = subprocess.run(
            [httrack, "-#test=tag-dump", path], capture_output=True, check=False
        )
    finally:
        os.unlink(path)
    lines = r.stdout.decode("latin-1").split("\n")
    if r.returncode != 0 or len(lines) != len(inputs) + 1:
        sys.exit("tag-dump failed (%d): %s" % (r.returncode, r.stderr[-500:]))
    return lines[:-1]


def cmd_random(args):
    rnd = random.Random(args.seed)
    inputs = [generate(rnd) for _ in range(args.count)]
    got = dump(args.httrack, inputs)
    bad = 0
    for src, line in zip(inputs, got):
        want = expect(src)
        if line != want:
            bad += 1
            if bad <= args.show:
                print("DIFF %s\n  want %s\n  got  %s" % (escape(src), want, line))
    print("tag-read-diff: %d inputs, %d differ" % (len(inputs), bad))
    return 1 if bad else 0


def html5lib_inputs(root):
    """The inputs of the html5lib-tests tokenizer cases that hold a '<', as
    UTF-8 bytes read one char per byte."""
    out = []
    for path in sorted(glob.glob(os.path.join(root, "tokenizer", "*.test"))):
        with open(path, encoding="utf-8") as f:
            tests = json.load(f).get("tests", [])
        for t in tests:
            if t.get("doubleEscaped"):
                continue
            src = t["input"]
            if "<" not in src:
                continue
            raw = src.encode("utf-8", "surrogatepass").decode("latin-1")
            prefix = {
                "RCDATA state": "<title>",
                "RAWTEXT state": "<style>",
                "Script data state": "<script>",
                "PLAINTEXT state": "<plaintext>",
            }
            for state in t.get("initialStates", ["Data state"]):
                out.append(prefix.get(state, "") + raw)
    return out


def file_inputs(path):
    out = []
    with open(path, encoding="latin-1") as f:
        for ln in f:
            ln = ln.rstrip("\n")
            if not ln.strip() or ln.startswith("#"):
                continue
            src = ln.split("\t")[0]
            src = (
                literal(ast.parse(src[3:], mode="eval").body)
                if src[:3] == "py:"
                else src
            )
            if len(src) <= MAX_CASE:
                out.append(src)
    return out


def literal(node):
    """A py: line: string literals joined by '+', each maybe times an int."""
    if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Add):
        return literal(node.left) + literal(node.right)
    if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Mult):
        return literal(node.left) * ast.literal_eval(node.right)
    return ast.literal_eval(node)


def case_name(path):
    """A file of this tree by its path in it, any other by its name."""
    top = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    rel = os.path.relpath(os.path.abspath(path), top)
    return os.path.basename(path) if rel.startswith("..") else rel


def cmd_corpus(args):
    seen, groups = set(), []
    if args.html5lib:
        groups.append(("html5lib-tests tokenizer", html5lib_inputs(args.html5lib)))
    for path in args.cases or []:
        groups.append((case_name(path), file_inputs(path)))
    print("# The tag reader's cases: escaped input, TAB, the oracle's tokens.")
    print("# Rebuild: tools/tag-read-diff.py corpus --html5lib DIR, then --cases")
    print("# for each --- file below in order; never edit a token by hand.")
    for name, inputs in groups:
        print("# --- %s" % name)
        for src in inputs:
            if src in seen:
                continue
            seen.add(src)
            print("%s\t%s" % (escape(src), expect(src)))
    return 0


def unescape(s):
    """Undo escape(), as the self-test does."""
    out, i = [], 0
    while i < len(s):
        c = s[i]
        if c == "\\":
            e = s[i + 1]
            if e == "x":
                out.append(chr(int(s[i + 2 : i + 4], 16)))
                i += 4
                continue
            c = "\t\n\r\f\v\0\\"["tnrfv0\\".index(e)]
            i += 1
        out.append(c)
        i += 1
    return "".join(out)


def cmd_check(args):
    bad = n = 0
    with open(args.cases, encoding="latin-1") as f:
        for ln in f:
            ln = ln.rstrip("\n")
            if not ln or ln.startswith("#"):
                continue
            src, want = ln.split("\t")
            n += 1
            if expect(unescape(src)) != want:
                bad += 1
                print("STALE %s" % src)
    print("tag-read-diff: %d cases, %d stale" % (n, bad))
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("random")
    r.add_argument("--httrack", required=True)
    r.add_argument("--seed", type=int, default=1)
    r.add_argument("--count", type=int, default=1000)
    r.add_argument("--show", type=int, default=5)
    c = sub.add_parser("corpus")
    c.add_argument("--html5lib", help="html5lib-tests checkout")
    c.add_argument("--cases", action="append", help="file of inputs")
    k = sub.add_parser("check")
    k.add_argument("cases")
    args = ap.parse_args()
    return {"random": cmd_random, "corpus": cmd_corpus, "check": cmd_check}[args.cmd](
        args
    )


if __name__ == "__main__":
    sys.exit(main())
