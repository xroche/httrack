#!/usr/bin/env python3
"""Report the macros libhttrack reads that a hand-written config.h leaves out.

A config.h settles a macro with #define, #undef, or a "/* #undef NAME */" line
as configure writes it. Comments and #if 0 blocks settle nothing. The macro
list comes from src/libhttrack-config.h.template, where a macro is optional
when the line above it starts with "/* Optional". Exits 1 and lists the
missing names.
"""

import argparse
import os
import re
import sys

TEMPLATE = os.path.join(
    os.path.dirname(os.path.abspath(__file__)),
    "..",
    "src",
    "libhttrack-config.h.template",
)
NAME = r"([A-Za-z_][A-Za-z0-9_]*)"
COMMENTED_UNDEF = re.compile(r"^\s*/\*\s*#\s*undef\s+" + NAME + r"\s*\*/\s*$")
DIRECTIVE = re.compile(r"^\s*#\s*(define|undef)\s+" + NAME)
COND = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)")


def read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def drop_if0(lines):
    """Remove the lines an #if 0 block (up to its #else or #endif) hides."""
    out, depth, dead = [], 0, 0
    for line in lines:
        m = COND.match(line)
        if m:
            kw, rest = m.group(1), m.group(2).strip()
            if kw.startswith("if"):
                depth += 1
                if not dead and kw == "if" and rest == "0":
                    dead = depth
                    continue
            elif kw in ("else", "elif") and dead == depth:
                dead = 0
                continue
            elif kw == "endif":
                depth -= 1
                if dead == depth + 1:
                    dead = 0
                    continue
        if not dead:
            out.append(line)
    return out


def settled_macros(text):
    """Return the names a config.h defines or undefines outside comments."""
    lines = drop_if0(text.splitlines())
    names = set()
    code = []
    for line in lines:
        m = COMMENTED_UNDEF.match(line)
        if m:
            names.add(m.group(1))
            code.append("")
        else:
            code.append(line)
    stripped = re.sub(
        r"/\*.*?\*/",
        lambda m: "\n" * m.group(0).count("\n"),
        "\n".join(code),
        flags=re.S,
    )
    stripped = re.sub(r"//[^\n]*", "", stripped)
    for line in stripped.splitlines():
        m = DIRECTIVE.match(line)
        if m:
            names.add(m.group(2))
    return names


def template_macros(path):
    """Return (required, optional) macro names listed in the template."""
    required, optional = [], []
    prev = ""
    for line in read(path).splitlines():
        m = DIRECTIVE.match(line) or COMMENTED_UNDEF.match(line)
        if m:
            dest = optional if prev.startswith("/* Optional") else required
            dest.append(m.group(m.lastindex))
        prev = line
    return required, optional


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("config_h", help="the config.h to check")
    ap.add_argument("--template", default=TEMPLATE, help="the macro list")
    args = ap.parse_args()

    required, _ = template_macros(args.template)
    if not required:
        sys.exit(f"{args.template}: no macro found")
    settled = settled_macros(read(args.config_h))
    missing = [m for m in required if m not in settled]
    for m in missing:
        print(f"{args.config_h}: missing {m}")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
