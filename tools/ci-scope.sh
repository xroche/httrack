#!/bin/bash
# Should a pull request run every CI leg? Prints true or false, and why on stderr.
# Usage: ci-scope.sh <pulls/N/files JSON, pages concatenated> <labels, one per line>
set -euo pipefail

list=$1
labels=$2

# A rename counts under both names. A file added, removed, renamed or copied
# under tools/, data/, doc/ or tests/ (but a numbered .test, which configure
# globs), or a new src/ header, moves a Makefile.am entry, which only distcheck
# checks.
paths=$(jq -r '.[] | .filename, (.previous_filename // empty),
    (select(.status != "modified" and .status != "changed")
        | .filename, (.previous_filename // empty)
        | select(test("^(tools|data|doc|tests)/|^src/.*\\.h$")
            and (test("^tools/parser-corpus/|^tests/[0-9]+_[^/]*\\.test$") | not))
        | "moved:" + .)' "$list")
count=$(jq -s 'map(length) | add // 0' "$list")
# GitHub leaves out the patch of a large diff, and of a binary file.
nopatch=$(jq -r '.[] | select(.patch == null) | .filename | select(test("[.][ch]$"))' "$list")
tls=$(jq -r '.[].patch // ""' "$list" |
    command grep -cE '^[-+].*(HTS_USEOPENSSL|HTTPS_SUPPORT|openssl|SSL_)' || true)
build=$(command grep -E '^(moved:|configure\.ac|(.*/)?Makefile\.am|m4/|debian/|\.github/|src/vcpkg\.json|.*\.vcxproj)' <<<"$paths" || true)

if command grep -qx full-ci "$labels"; then
    echo "full: the full-ci label" >&2
elif test "$count" -eq 0 || test "$count" -ge 3000; then
    echo "full: the API lists $count files, so the list may be cut" >&2
elif test -n "$build"; then
    echo "full: build, packaging or CI files changed: $(tr '\n' ' ' <<<"$build")" >&2
elif test -n "$nopatch"; then
    echo "full: no patch to scan for TLS in $(tr '\n' ' ' <<<"$nopatch")" >&2
elif test "$tls" -gt 0; then
    echo "full: $tls changed lines touch TLS" >&2
else
    echo "PR subset: no build, packaging, CI or TLS change" >&2
    echo false
    exit 0
fi
echo true
