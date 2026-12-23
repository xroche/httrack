#!/usr/bin/env python3
"""Write tests/tag-html5lib-cases.txt from an html5lib-tests checkout.

  html5lib-tag-cases.py HTML5LIB_TESTS_DIR > tests/tag-html5lib-cases.txt

Each tokenizer case that holds a '<' becomes one line, with html5lib-tests'
own expected tokens: STATE, TAB, the escaped input, then one TAB-led field
per token. `-#test=tag-html5lib` reads the file and compares the tag reader
with it, with no Python at test time.

STATE is data, rcdata:NAME, rawtext:NAME or script:NAME, where NAME is the
case's lastStartTag. A token is S|name|attr|value... (S/ when self-closing),
E|name, C|data, D for a DOCTYPE or P for a processing instruction, whose
extent alone is compared: the reader reads "<?" up to the first '>' (Q12).
Character tokens are left out, because the reader reads no text. Names are
lower case, the first of two attributes with one name wins, and bytes are
escaped as in tests/tag-read-cases.txt, plus '|' as \\x7c. The input is
UTF-8 with CR and CR LF folded into LF (13.2.3.5), so the cases test the
tokenizer and not the input stream.

A case the reader does not follow by design is listed as "# excluded", with
its reason.
"""

import json
import os
import subprocess
import sys

UPSTREAM = "https://github.com/html5lib/html5lib-tests"
FILES = (
    "contentModelFlags",
    "domjs",
    "entities",
    "escapeFlag",
    "pendingSpecChanges",
    "test1",
    "test2",
    "test3",
    "test4",
)
STATES = {
    "Data state": "data",
    "RCDATA state": "rcdata",
    "RAWTEXT state": "rawtext",
    "Script data state": "script",
}


def escape(b):
    out = []
    for o in b:
        c = chr(o)
        if c == "\\":
            out.append("\\\\")
        elif c in "\t\n\r\f\v\0":
            out.append("\\" + "tnrfv0"["\t\n\r\f\v\0".index(c)])
        elif o < 0x20 or o >= 0x7F or c == "|":
            out.append("\\x%02x" % o)
        else:
            out.append(c)
    return "".join(out)


def utf8(s):
    return escape(s.encode("utf-8"))


def unescape(s):
    """Undo doubleEscaped: \\uXXXX escapes, maybe lone surrogates."""
    return json.loads('"%s"' % s.replace('"', '\\"'))


def undo(x):
    if isinstance(x, str):
        return unescape(x)
    if isinstance(x, dict):
        return {unescape(k): unescape(v) for k, v in x.items()}
    return x


def tokens(output):
    out = []
    for t in output:
        if t[0] == "StartTag":
            head = "S/" if len(t) > 3 and t[3] else "S"
            parts = [head, utf8(t[1])]
            for name, value in t[2].items():
                parts += [utf8(name), utf8(value)]
            out.append("|".join(parts))
        elif t[0] == "EndTag":
            out.append("E|" + utf8(t[1]))
        elif t[0] == "Comment":
            out.append("C|" + utf8(t[1]))
        elif t[0] == "DOCTYPE":
            out.append("D")
        elif t[0] == "ProcessingInstruction":
            out.append("P")
    return out


def excluded(case, src, state, last):
    """Why the reader does not follow this case, or None."""
    if state not in STATES:
        return {
            "PLAINTEXT state": "PLAINTEXT is all text, so no tag is read",
            "CDATA section state": "Q6: CDATA needs foreign content",
        }[state]
    if "\0" in src:
        return "Q5: a NUL byte reads as a space"
    try:
        src.encode("utf-8")
    except UnicodeEncodeError:
        return "a lone surrogate has no UTF-8 form"
    if state == "script" and last not in (None, "script"):
        return "script states end only at </script>"
    if state in ("rcdata", "rawtext") and last == "script":
        return "a script body always takes the script states"
    if "&" in src and any(
        t[0] == "StartTag" and any(v not in src for v in t[2].values())
        for t in case["output"]
    ):
        return "a character reference in a value: the reader returns raw bytes"
    return None


def main():
    root = sys.argv[1]
    commit = subprocess.run(
        ["git", "-C", root, "rev-parse", "HEAD"],
        capture_output=True,
        text=True,
        check=True,
    ).stdout.strip()
    print("# html5lib-tests tokenizer cases with their expected tokens.")
    print("# Upstream: %s at %s," % (UPSTREAM, commit))
    print("# files tokenizer/{%s}.test." % ",".join(FILES))
    print("# Rebuild: tools/html5lib-tag-cases.py DIR; never edit by hand.")
    print("#")
    with open(os.path.join(root, "LICENSE"), encoding="utf-8") as f:
        for ln in f.read().rstrip("\n").split("\n"):
            print(("# " + ln).rstrip())
    seen = set()
    for name in FILES:
        path = os.path.join(root, "tokenizer", name + ".test")
        with open(path, encoding="utf-8") as f:
            cases = json.load(f).get("tests", [])
        for case in cases:
            src = case["input"]
            if case.get("doubleEscaped"):
                src = unescape(src)
                for t in case["output"]:
                    t[1:] = [undo(x) for x in t[1:]]
            if "<" not in src:
                continue
            src = src.replace("\r\n", "\n").replace("\r", "\n")
            last = case.get("lastStartTag")
            for state in case.get("initialStates", ["Data state"]):
                why = excluded(case, src, state, last)
                key = (state, last, src)
                if key in seen:
                    continue
                seen.add(key)
                if why is not None:
                    print("# excluded %s: %s: %s" % (name, case["description"], why))
                    continue
                head = STATES[state]
                if head != "data":
                    head += ":" + (last or "")
                print("\t".join([head, utf8(src)] + tokens(case["output"])))
    return 0


if __name__ == "__main__":
    sys.exit(main())
