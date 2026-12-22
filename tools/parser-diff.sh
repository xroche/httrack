#!/bin/bash
#
# Differential for src/htsparse.c. --help says how to run it.
#
# It compares three signals, normalized where two runs of one binary differ:
#   - every mirrored file. The footer is off because its {date} is a clock.
#   - hts-changes.json, sorted because adjacent fetches race.
#   - hts-log.txt, the only record of a scanned but filtered link.
#
# hts-cache is dropped because it stores mtimes, and hts-run.json because it
# holds the clock. A binary that knows --events runs with it, so the event code
# runs too. Its hts-events.jsonl is dropped, because the baseline may lack it.

set -euo pipefail

progdir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
srcdir=$(CDPATH='' cd -- "$progdir/.." && pwd)
server="$srcdir/tests/local-server.py"
corpus="$progdir/parser-corpus"
entry=/index.html

baseline=
keep=0
mode=release
jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)

die() {
    echo "parser-diff: $*" >&2
    exit 2
}

usage() {
    cat <<'EOF'
Crawl tools/parser-corpus/ with a released httrack and with the working tree's,
once per leg, then diff the two mirrors of each leg. A leg is an option set
such as -K or -%M. Exit 0 when every leg agrees, 1 when one differs, 2 on a
harness failure. The header comment of this script lists what the diff drops.

Everything is built and crawled under a temporary directory, which is removed
on exit unless --keep is given. A SIGKILL leaves it behind.

Options:
  --baseline REF  git ref to build the baseline from (default: newest X.Y.Z tag)
  --keep          keep the temporary directory, to read the two mirrors
  --self-check    the tree against itself, which must be clean on every leg,
                  then against a mutant that finds more links and one that finds
                  fewer, each of which every leg must report
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
    --baseline)
        baseline=$2
        shift 2
        ;;
    --keep)
        keep=1
        shift
        ;;
    --self-check)
        mode=self-check
        shift
        ;;
    -h | --help)
        usage
        exit 0
        ;;
    *) die "unknown option $1 (try --help)" ;;
    esac
done

[ -r "$server" ] || die "no $server"
[ -d "$corpus" ] || die "no corpus directory $corpus"
command -v python3 >/dev/null || die "python3 is needed to serve the corpus"

# Two floors, because httrack exits 0 having fetched nothing and two empty
# mirrors agree. Every file git tracks in the corpus must be on disk, so a lost
# one cannot shrink the mirror floor with it.
git -C "$srcdir" rev-parse --is-inside-work-tree >/dev/null 2>&1 ||
    die "$srcdir is not a git checkout, so the expected corpus is unknown"
[ -n "$(git -C "$srcdir" ls-files -- "$corpus")" ] || die "git tracks no file under $corpus"
missing=$(git -C "$srcdir" ls-files --deleted -- "$corpus")
[ -z "$missing" ] || die "corpus files missing on disk: $missing"
corpus_files=$(find "$corpus" -type f | wc -l)
min_files=$((corpus_files * 4 / 5))
# A third floor, on bytes. The two above count files and URLs, so two mirrors
# whose pages all came out empty clear them and compare equal.
corpus_bytes=$(find "$corpus" -type f -exec cat {} + | wc -c)
min_bytes=$((corpus_bytes / 2))

server_pid=
cleanup() {
    set +e
    [ -n "$server_pid" ] && kill "$server_pid" 2>/dev/null
    [ -n "$server_pid" ] && wait "$server_pid" 2>/dev/null
    if [ -n "${workdir:-}" ] && [ "$keep" = 0 ]; then
        rm -rf "$workdir"
    elif [ -n "${workdir:-}" ]; then
        echo "parser-diff: kept $workdir" >&2
    fi
}
trap 'set +e; cleanup' EXIT
trap 'exit 2' HUP INT TERM

# mktemp owns the name, so the removal above reaches only what this run made.
workdir=$(mktemp -d "${TMPDIR:-/tmp}/parser-diff.XXXXXX") || die "mktemp failed"

# Echo the newest release tag, ordered by version rather than by creation date.
newest_tag() {
    git -C "$srcdir" tag -l |
        sed -n 's/^\([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\)$/\1/p' |
        sort -t. -k1,1n -k2,2n -k3,3n |
        tail -1
}

# Copy $1 to $2 without .git, so no build touches the real checkout.
copy_tree() {
    mkdir -p "$2"
    (cd "$1" && tar --exclude=.git -cf - .) | (cd "$2" && tar -xf -)
}

# Export the tree at $2 into $3, coucal included, without touching $1's refs.
export_ref() {
    local src=$1 ref=$2 dst=$3 sha mod commit
    # Resolve in $src, because the clone's origin/master is $src's local master.
    commit=$(git -C "$src" rev-parse --verify --quiet "$ref^{commit}") ||
        die "no such ref: $ref"
    git clone --quiet --shared --no-checkout "$src" "$dst" ||
        die "cannot clone $src"
    git -C "$dst" checkout --quiet "$commit" || die "no such ref: $ref"
    sha=$(git -C "$dst" rev-parse "HEAD:src/coucal" 2>/dev/null) || sha=
    mod="$(git -C "$src" rev-parse --git-common-dir)/modules/src/coucal"
    mkdir -p "$dst/src/coucal"
    if [ -n "$sha" ] && [ -d "$mod" ] &&
        git --git-dir="$mod" archive "$sha" 2>/dev/null | tar -x -C "$dst/src/coucal"; then
        :
    else
        git -C "$dst" submodule update --init src/coucal ||
            die "cannot populate src/coucal at $ref"
    fi
    # The clone shares $src's object store, but the build reads files only.
    rm -rf "$dst/.git"
}

# Build httrack from $1 into $2 and echo the binary's path.
build_tree() {
    local src=$1 bld=$2 log
    log="$bld.log"
    mkdir -p "$bld"
    # One && chain, because bash 3.2 drops errexit inside a subshell guarded by ||.
    (
        cd "$src" && bash ./bootstrap &&
            cd "$bld" && bash "$src/configure" --disable-dependency-tracking &&
            make -j"$jobs"
    ) >"$log" 2>&1 || {
        tail -30 "$log" >&2
        die "build of $src failed, see $log"
    }
    echo "$bld/src/httrack"
}

# This sets server_pid and server_port in the caller's shell, for cleanup.
start_server() {
    local root=$1 tries=0
    server_port=
    python3 "$server" --root "$root" >"$workdir/server.log" 2>&1 &
    server_pid=$!
    while [ -z "$server_port" ] && [ "$tries" -lt 200 ]; do
        server_port=$(sed -n 's/^PORT \([0-9][0-9]*\)$/\1/p' "$workdir/server.log" | head -1)
        kill -0 "$server_pid" 2>/dev/null || break
        [ -n "$server_port" ] || sleep 0.1
        tries=$((tries + 1))
    done
    [ -n "$server_port" ] || {
        cat "$workdir/server.log" >&2
        die "the test server never announced a port"
    }
}

# SITEBASE and SITEHOSTREL only resolve once the ephemeral port is known, which
# is why the corpus is served from a copy. Reads base_url and base_host.
expand_corpus() {
    local root=$1 list f
    list="$workdir/corpus-files"
    find "$root" -type f \
        \( -name '*.html' -o -name '*.xml' -o -name '*.css' -o -name '*.js' \
        -o -name '*.txt' -o -name '*.svg' -o -name '*.vtt' \) >"$list"
    # Read from a file, not a pipe, because a sed failure in a pipeline's subshell
    # would leave a half-written page behind and still look like a success.
    while IFS= read -r f; do
        sed -e "s|SITEBASE|$base_url|g" -e "s|SITEHOSTREL|//$base_host|g" \
            "$f" >"$f.pd"
        mv "$f.pd" "$f"
    done <"$list"
}

# Every leg's name. leg_opts below gives the options each one adds.
legs="default K K3 K4 x P0 Z M footer N N0 update continue"

# Set leg_args to the options leg $1 adds to the default crawl.
leg_opts() {
    case "$1" in
    default) leg_args=() ;;
    K | K3 | K4) leg_args=("-$1") ;;
    x) leg_args=(-x) ;;
    P0) leg_args=(-%P0) ;;
    Z) leg_args=(-%Z) ;;
    M) leg_args=(-%M) ;;
    # Every field but {date}, {lastmodified} and {version}, which differ
    # between runs or between the two builds.
    footer) leg_args=(-%F '<!-- {url} {addr} {path} {mime} {charset} {status} {size} -->') ;;
    N) leg_args=(-N '%h%p/%n-%t-%N') ;;
    # Probes each link of unknown type before its parent is saved.
    N0) leg_args=(-%N0) ;;
    # Crawled with no extra option, then updated, and for continue also
    # continued, in place. Each run rewrites the log, so each needs its own leg.
    update | continue) leg_args=() ;;
    *) die "no such leg: $1" ;;
    esac
}

# Run httrack $1 in directory $2 with leg $3's options, appending its output to
# $4. Any further arguments are passed on.
run_httrack() {
    local bin=$1 dir=$2 leg=$3 log=$4
    shift 4
    leg_opts "$leg"
    # shellcheck disable=SC2086 # sitemap_args and events_arg are deliberate splits
    (cd "$dir" && "$bin" "$base_url$entry" -O . -q -%F '' --changes \
        $events_arg $sitemap_args ${leg_args[@]+"${leg_args[@]}"} "$@") >>"$log" 2>&1
}

# Crawl the running server into $workdir/mirror-$2-<leg> with the binary $1,
# one leg per background job. Reads base_url, entry and sitemap_args.
crawl() {
    local bin=$1 name=$2 leg dir log pids="" pid failed="" help
    help=$("$bin" --help 2>&1 || true)
    events_arg=
    case $help in *--events*) events_arg=--events ;; esac
    for leg in $legs; do
        dir="$workdir/mirror-$name-$leg"
        log="$workdir/crawl-$name-$leg.out"
        rm -rf "$dir"
        mkdir -p "$dir"
        : >"$log"
        if [ "$leg" = update ]; then
            (run_httrack "$bin" "$dir" "$leg" "$log" &&
                run_httrack "$bin" "$dir" "$leg" "$log" --update) &
        elif [ "$leg" = continue ]; then
            (run_httrack "$bin" "$dir" "$leg" "$log" &&
                run_httrack "$bin" "$dir" "$leg" "$log" --update &&
                run_httrack "$bin" "$dir" "$leg" "$log" --continue) &
        else
            run_httrack "$bin" "$dir" "$leg" "$log" &
        fi
        pids="$pids $!:$leg"
    done
    for pid in $pids; do
        wait "${pid%%:*}" || failed="$failed ${pid#*:}"
    done
    for leg in $failed; do
        tail -20 "$workdir/crawl-$name-$leg.out" >&2
    done
    [ -z "$failed" ] || die "the $name crawl failed on leg(s):$failed"
}

# Flatten hts-changes.json into one line per entry. The header comment says what
# is dropped and why.
changes_py='
import json, sys
d = json.load(open(sys.argv[1]))
for k in ("schema", "first_crawl", "partial", "purged"):
    print("header", k, d.get(k))
print("header counts", json.dumps(d.get("counts", {}), sort_keys=True))
for state in ("new", "changed", "unchanged", "gone", "stale"):
    rows = d.get(state) or []
    for e in sorted(rows, key=lambda e: (e.get("url", ""), e.get("file", ""))):
        print("entry", state, e.get("url"), e.get("file"), e.get("size"))
'

# Rewrite the -%M archive $1 in place: drop its Date and Message-ID, which
# carry the clock, name its boundary BOUNDARY, and sort the parts, which are
# written in completion order.
mht_py='
import re, sys
path = sys.argv[1]
data = open(path, "rb").read()
m = re.search(rb"boundary=\"([^\"]+)\"", data)
if not m:
    sys.exit("no boundary in " + path)
data = data.replace(m.group(1), b"BOUNDARY")
body, end, tail = data.rpartition(b"--BOUNDARY--")
if not end:
    sys.exit("no closing boundary in " + path)
head, *parts = body.split(b"--BOUNDARY\r\n")
head = re.sub(rb"(?m)^(Date|Message-ID): [^\n]*\n", b"", head)
parts = b"".join(b"--BOUNDARY\r\n" + p for p in sorted(parts))
open(path, "wb").write(head + parts + end + tail)
'

# Snapshot the mirror at $1 into $2, dropping what two runs of one binary
# disagree on. The header comment says what goes and why.
normalize() {
    local src=$1 dst=$2 f
    rm -rf "$dst"
    mkdir -p "$dst/files"
    (cd "$src" && tar -cf - .) | (cd "$dst/files" && tar -xf -)
    rm -rf "$dst/files/hts-cache"
    rm -f "$dst/files/hts-events.jsonl" "$dst/files/hts-run.json"
    : >"$dst/CHANGES"
    if [ -f "$dst/files/hts-changes.json" ]; then
        python3 -c "$changes_py" "$dst/files/hts-changes.json" >"$dst/CHANGES" ||
            die "cannot read $dst/files/hts-changes.json"
        rm -f "$dst/files/hts-changes.json"
    fi
    # The generated index, the -x error page and a moved-page stub credit the
    # engine by version, so without this a release branch's own bump reads as a
    # parser difference. The version alone goes, which leaves a real change to
    # that line visible.
    (cd "$dst/files" && LC_ALL=C grep -rla --exclude=hts-log.txt \
        'HTTrack Website Copier/' .) >"$dst/stamped" || true
    while IFS= read -r f; do
        sed -e 's|\(Website Copier/\)[^ ]*|\1VERSION|g' \
            "$dst/files/$f" >"$dst/files/$f.pd" ||
            die "cannot normalize $dst/files/$f"
        mv "$dst/files/$f.pd" "$dst/files/$f"
    done <"$dst/stamped"
    rm -f "$dst/stamped"
    if [ -f "$dst/files/index.mht" ]; then
        python3 -c "$mht_py" "$dst/files/index.mht" ||
            die "cannot normalize $dst/files/index.mht"
    fi
    : >"$dst/LOG"
    if [ -f "$dst/files/hts-log.txt" ]; then
        # Keep the verdict and counts of both status line formats, and drop
        # the old format's extra lines.
        sed -e '1,2d' \
            -e 's/^[0-9][0-9]:[0-9][0-9]:[0-9][0-9]	//' \
            -e 's|^HTTrack Website Copier/[^ ]* mirror \([a-z]*\) .* \([0-9][0-9]*\) links scanned, \([0-9][0-9]*\) files written.*|mirror \1: \2 links scanned, \3 files written|' \
            -e '/^(No errors, [0-9][0-9]* warnings, [0-9][0-9]* messages)$/d' \
            -e '/^([0-9][0-9]* errors, [0-9][0-9]* warnings, [0-9][0-9]* messages)$/d' \
            -e '/^([0-9][0-9]* links failed to transfer, so the mirror is incomplete)$/d' \
            -e '/^(Multipath TCP: .*)$/d' -e '/^(IPv[46] .*)$/d' \
            "$dst/files/hts-log.txt" >"$dst/LOG" ||
            die "cannot normalize $dst/files/hts-log.txt"
        rm -f "$dst/files/hts-log.txt"
    fi
}

# Compare the two mirrors. Returns 1 when they differ.
compare() {
    local na="$workdir/norm-$1" nb="$workdir/norm-$2" side files fetched bytes rc=0
    normalize "$workdir/mirror-$1" "$na"
    normalize "$workdir/mirror-$2" "$nb"
    for side in "$1" "$2"; do
        files=$(find "$workdir/norm-$side/files" -type f | wc -l)
        fetched=$(grep -c '^entry ' "$workdir/norm-$side/CHANGES" || true)
        [ "$files" -ge "$min_files" ] ||
            die "the $side mirror holds $files files, under the corpus floor of $min_files"
        [ "$fetched" -ge "$min_files" ] ||
            die "the $side crawl fetched $fetched URLs, under the corpus floor of $min_files"
        bytes=$(find "$workdir/norm-$side/files" -type f -exec cat {} + | wc -c)
        [ "$bytes" -ge "$min_bytes" ] ||
            die "the $side mirror holds $bytes bytes, under the corpus floor of $min_bytes"
        [ -s "$workdir/norm-$side/LOG" ] ||
            die "the $side mirror left an empty hts-log.txt, so the scan signal is gone"
        echo "$side: $files files, $fetched fetched, $bytes bytes"
    done
    diff -ru "$na" "$nb" >"$workdir/diff-$1-$2.txt" 2>&1 || rc=1
    if [ "$rc" = 0 ]; then
        echo "no difference: $1 and $2 mirror the corpus identically"
    else
        echo "DIFFERENCE between $1 and $2:"
        cat "$workdir/diff-$1-$2.txt"
    fi
    return "$rc"
}

# Compare crawl $1 against crawl $2 on every leg, and set legs_differ to the
# legs where they differ. Returns 1 when one does.
compare_legs() {
    local leg
    legs_differ=
    for leg in $legs; do
        echo
        echo "parser-diff: leg $leg"
        compare "$1-$leg" "$2-$leg" || legs_differ="$legs_differ $leg"
    done
    [ -z "$legs_differ" ]
}

docroot="$workdir/docroot"
mkdir -p "$docroot"
(cd "$corpus" && tar -cf - .) | (cd "$docroot" && tar -xf -)

start_server "$docroot"
base_host="127.0.0.1:$server_port"
base_url="http://$base_host"
expand_corpus "$docroot"
# The server owns /sitemap.xml and /robots.txt, which httrack reads from the
# host root only, so the corpus names its own sitemap and the crawl points at it.
sitemap_args=
if [ -f "$docroot/corpus-sitemap.xml" ]; then
    sitemap_args="--sitemap-url $base_url/corpus-sitemap.xml"
fi
echo "parser-diff: corpus $corpus served at $base_url$entry"

# Before the builds, because two sides at one commit are one binary and print
# the same "no difference" a real pass prints.
if [ "$mode" = release ]; then
    [ -n "$baseline" ] || baseline=$(newest_tag)
    [ -n "$baseline" ] || die "no X.Y.Z tag found, pass --baseline"
    git -C "$srcdir" rev-parse --verify --quiet "$baseline^{commit}" >/dev/null ||
        die "no such ref: $baseline"
    # The tracked floor follows a deletion, so refuse one: the corpus only grows.
    lost=$(git -C "$srcdir" diff -M --name-only --diff-filter=D "$baseline" -- "$corpus")
    [ -z "$lost" ] || die "corpus files deleted since $baseline: $lost"
    if git -C "$srcdir" diff --quiet "$baseline" HEAD -- src &&
        git -C "$srcdir" diff --quiet HEAD -- src; then
        die "src/ is identical at $baseline and in the tree, so both sides are one binary"
    fi
fi

echo "parser-diff: building the tree under test"
copy_tree "$srcdir" "$workdir/src-tree"
tree_httrack=$(build_tree "$workdir/src-tree" "$workdir/bld-tree")
[ -r "$tree_httrack" ] || die "no tree binary at $tree_httrack"

case "$mode" in
release)
    echo "parser-diff: building the baseline at $baseline"
    export_ref "$srcdir" "$baseline" "$workdir/src-baseline"
    base_httrack=$(build_tree "$workdir/src-baseline" "$workdir/bld-baseline")
    [ -r "$base_httrack" ] || die "no baseline binary at $base_httrack"
    crawl "$base_httrack" baseline
    crawl "$tree_httrack" tree
    rc=0
    compare_legs baseline tree || rc=1
    echo
    [ "$rc" = 0 ] && echo "parser-diff: no leg differs" ||
        echo "parser-diff: legs that differ:$legs_differ"
    exit "$rc"
    ;;
self-check)
    # Each mutant edits one hts_attrs link row: widen adds cite, narrow drops
    # data-srcset. make check misses both. The corpus's "1x" descriptor
    # keeps the dirty-attribute fallback from rescuing data-srcset.
    mutant_file=src/htsparse.c

    crawl "$tree_httrack" reference
    crawl "$tree_httrack" rerun
    noise_rc=0
    compare_legs reference rerun || noise_rc=1
    noisy_legs=$legs_differ

    # A leg whose mirror equals the default one reaches no writer of its own,
    # so it would only repeat the default leg's verdict.
    same_legs=
    for leg in $legs; do
        [ "$leg" = default ] && continue
        if diff -r "$workdir/norm-reference-default" \
            "$workdir/norm-reference-$leg" >/dev/null 2>&1; then
            same_legs="$same_legs $leg"
        fi
    done

    missed=0
    for direction in widen narrow; do
        echo
        echo "parser-diff: planting the $direction mutant in a copy of the tree"
        mutant="$workdir/src-$direction"
        copy_tree "$srcdir" "$mutant"
        [ -f "$mutant/$mutant_file" ] || die "no $mutant_file in $srcdir"
        # The newline is escaped, because BSD sed takes no \n in a replacement.
        case "$direction" in
        widen)
            match='    {"background", HTS_ATTR_LINK},'
            repl='    {"background", HTS_ATTR_LINK},\
    {"cite", HTS_ATTR_LINK},'
            ;;
        narrow)
            match='    {"data-srcset", HTS_ATTR_LINK},'
            repl=''
            ;;
        esac
        hits=$(grep -c "^$match" "$mutant/$mutant_file" || true)
        [ "$hits" = 1 ] ||
            die "the $direction pattern matches $hits times in $mutant_file, not once"
        sed "s|^$match.*\$|$repl|" "$mutant/$mutant_file" >"$mutant/$mutant_file.pd"
        mv "$mutant/$mutant_file.pd" "$mutant/$mutant_file"
        mutant_httrack=$(build_tree "$mutant" "$workdir/bld-$direction")
        crawl "$mutant_httrack" "$direction"
        # Every leg must report the mutant, so the ones that do are not a pass.
        mutant_missed=
        for leg in $legs; do
            echo
            echo "parser-diff: leg $leg"
            if compare "reference-$leg" "$direction-$leg"; then
                mutant_missed="$mutant_missed $leg"
            fi
        done
        [ -z "$mutant_missed" ] || missed=$((missed + 1))
        printf 'self-check: %-25s ... %s\n' "the $direction mutant" \
            "$([ -z "$mutant_missed" ] && echo reported ||
                echo "MISSED on$mutant_missed")"
    done

    # Every release branch bumps the version, so a bump must read as no change.
    echo
    echo "parser-diff: planting a version bump in a copy of the tree"
    bumped="$workdir/src-version"
    copy_tree "$srcdir" "$bumped"
    # A release bumps both macros, and the footer's {version} reads the second.
    for macro in HTTRACK_VERSION HTTRACK_VERSIONID; do
        hits=$(grep -c "^#define $macro " "$bumped/src/htsglobal.h" || true)
        [ "$hits" = 1 ] ||
            die "$macro is defined $hits times in src/htsglobal.h, not once"
    done
    sed -e 's|^#define HTTRACK_VERSION .*$|#define HTTRACK_VERSION "9.99-9"|' \
        -e 's|^#define HTTRACK_VERSIONID .*$|#define HTTRACK_VERSIONID "9.99.9"|' \
        "$bumped/src/htsglobal.h" >"$bumped/src/htsglobal.h.pd"
    mv "$bumped/src/htsglobal.h.pd" "$bumped/src/htsglobal.h"
    bumped_httrack=$(build_tree "$bumped" "$workdir/bld-version")
    [ -r "$bumped_httrack" ] || die "no version binary at $bumped_httrack"
    crawl "$bumped_httrack" version
    version_rc=0
    compare_legs reference version || version_rc=1
    version_legs=$legs_differ

    echo
    printf 'self-check: %-25s ... %s\n' 'the tree against itself' \
        "$([ "$noise_rc" = 0 ] && echo clean || echo "NOISY on$noisy_legs")"
    printf 'self-check: %-25s ... %s\n' 'every leg against default' \
        "$([ -z "$same_legs" ] && echo distinct || echo "SAME on$same_legs")"
    printf 'self-check: %-25s ... %s\n' 'a bumped version' \
        "$([ "$version_rc" = 0 ] && echo quiet || echo "REPORTED on$version_legs")"
    [ "$noise_rc" = 0 ] || die "the tree does not compare clean against itself"
    [ -z "$same_legs" ] || die "leg(s)$same_legs mirror the corpus as the default leg does"
    [ "$version_rc" = 0 ] || die "a version bump alone is reported as a difference"
    [ "$missed" = 0 ] || die "$missed mutant(s) went unreported"
    echo "self-check: PASS"
    ;;
esac
