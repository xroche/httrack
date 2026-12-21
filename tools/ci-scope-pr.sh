#!/bin/bash
# Prints true or false for pull request <pr>, as tools/ci-scope.sh decides.
# Usage: ci-scope-pr.sh <owner/repo> <pr> <scratch dir>
set -euo pipefail

repo=$1
pr=$2
tmp=$3
here=$(dirname "$0")
# Seconds to wait before each retry, overridable so a test need not sleep.
delays=${CI_SCOPE_RETRY_DELAYS:-5 15}

# fetch <out> <gh api args...>: retries a failed call, and fails after the last.
fetch() {
    local out=$1 d
    shift
    for d in $delays ''; do
        if gh api "$@" >"$out"; then
            return 0
        fi
        test -n "$d" || return 1
        echo "gh api $* failed, retrying in ${d}s" >&2
        sleep "$d"
    done
}

# Read the label live, so a re-run sees one added after the push.
if fetch "$tmp/ci-scope-labels" --paginate "repos/$repo/issues/$pr/labels" --jq '.[].name' &&
    fetch "$tmp/ci-scope-files.json" --paginate "repos/$repo/pulls/$pr/files"; then
    bash "$here/ci-scope.sh" "$tmp/ci-scope-files.json" "$tmp/ci-scope-labels"
else
    # Every leg is always a safe answer.
    echo "::warning::ci-scope: the GitHub API kept failing, so every CI leg runs" >&2
    echo true
fi
