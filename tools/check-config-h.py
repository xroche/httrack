#!/usr/bin/env python3
"""Report the macros libhttrack reads that a hand-written config.h leaves out.

A config.h settles a macro by defining it or by holding a commented-out
"#undef NAME", as configure writes it. The macro list comes from
src/libhttrack-config.h.template. Exits 1 and lists the missing names.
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
SETTLED = re.compile(
    r"^\s*(?:#\s*define|/\*\s*#\s*undef)\s+([A-Za-z_][A-Za-z0-9_]*)", re.M
)
ENTRY = re.compile(
    r"^/\*(.*?)\*/\n(?:#define|/\* #undef) ([A-Za-z_][A-Za-z0-9_]*)", re.M | re.S
)


def read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def template_macros(path):
    """Return (required, optional) macro names listed in the template."""
    required, optional = [], []
    for comment, name in ENTRY.findall(read(path)):
        dest = optional if comment.strip().startswith("Optional") else required
        dest.append(name)
    return required, optional


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("config_h", help="the config.h to check")
    ap.add_argument("--template", default=TEMPLATE, help="the macro list")
    args = ap.parse_args()

    required, _ = template_macros(args.template)
    if not required:
        sys.exit(f"{args.template}: no macro found")
    settled = set(SETTLED.findall(read(args.config_h)))
    missing = [m for m in required if m not in settled]
    for m in missing:
        print(f"{args.config_h}: missing {m}")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
