#!/bin/bash
#
# local-server.py launch and crawl helpers, shared by local-crawl.sh and by the
# tests that drive the server themselves. Sourced, not run.

# shellcheck source=tests/testlib.sh
. "$(dirname "${BASH_SOURCE[0]}")/testlib.sh"

# Engine time cap, and the watchdog above it: the cap fires first on a healthy
# crawl, so only a genuine wedge trips the watchdog.
CRAWL_MAX_TIME=120
# A function, not a value: 72_watchdog-crawl and 258 set CRAWL_DEADLINE after
# this file is sourced.
crawl_deadline() { printf '%s\n' "${CRAWL_DEADLINE:-180}"; }

# Live servers, in start order; a stopped one leaves an empty slot. cleanup_push
# expands its arguments at push time, so a teardown holding the pid itself could
# not be disarmed, and 240 stops its server mid-test on purpose.
SRV_PIDS=()

# plant_unwritable PATH: put at PATH a name no save can write to or move away.
# root writes through a read-only file, so POSIX gets a link to itself. Windows
# gets a file a native python holds open with no sharing, until cleanup.
plant_unwritable() {
    local py file ready pid i
    if ! target_is_windows; then
        ln -s "${1##*/}" "$1"
        return
    fi
    py=$(find_python) || return 1
    echo "unwritable" >"$1" || return 1
    file=$(nativepath "$1")
    ready="${1}.ready"
    "$py" -c 'import ctypes, sys, time
k = ctypes.WinDLL("kernel32", use_last_error=True)
k.CreateFileW.restype = ctypes.c_void_p
h = k.CreateFileW(sys.argv[1], 0x80000000, 0, None, 3, 0x80, None)
if h is None or h == ctypes.c_void_p(-1).value:
    sys.exit("cannot hold %s: %d" % (sys.argv[1], ctypes.get_last_error()))
open(sys.argv[2], "w").close()
while True:
    time.sleep(60)' "$file" "$(nativepath "$ready")" </dev/null &
    pid=$!
    cleanup_push stop_server "$pid"
    for ((i = 0; i < 300; i++)); do
        test ! -e "$ready" || break
        kill -0 "$pid" 2>/dev/null || return 1
        sleep 0.1
    done
    test -e "$ready" || return 1
    rm -f "$ready"
    "$py" -c 'import os, sys
for probe in (lambda p: open(p, "ab"), lambda p: os.rename(p, p + "~")):
    try:
        probe(sys.argv[1])
    except PermissionError:
        continue
    sys.exit("still writable: " + sys.argv[1])' "$file"
}

# Teardown for the server in slot $1. Signalling a pid the system has since
# recycled would kill an unrelated process and then stall reap_bounded for its
# whole grace period, so a slot is read, not a pid.
local_server_reap() {
    local pid=${SRV_PIDS[$1]:-}
    test -n "$pid" || return 0
    SRV_PIDS[$1]=
    stop_server "$pid"
}

# Stop server $1 now and disarm its teardown, for a test whose next step needs
# the server gone.
local_server_stop() {
    local i
    for ((i = 0; i < ${#SRV_PIDS[@]}; i++)); do
        test "${SRV_PIDS[$i]:-}" != "$1" || SRV_PIDS[i]=
    done
    stop_server "$1"
}

# Start local-server.py on an ephemeral port and wait for its "PORT n" line.
# It sets SRV_PORT, SRV_PID, SRV_LOG and BASEURL. A second call overwrites them
# and truncates the default log, so a caller wanting two servers saves each set
# and passes its own --log. Options come before any server argument, and -- ends
# them:
#   --root DIR    tree to serve (default: the shared server-root fixture)
#   --log FILE    where the announcement lands (default: $tmpdir/server.log)
#   --env V=VAL   an environment variable for the server, repeatable
#   --tls         serve HTTPS with the test certificate; BASEURL says https
# shellcheck disable=SC2120 # most callers want the fixture and no options
local_server_start() {
    local root="${testdir}/server-root" log='' envs=() tls=() scheme=http
    while test $# -gt 0; do
        case $1 in
        --root)
            root=$2
            shift 2
            ;;
        --tls)
            scheme=https
            tls=(--tls --cert "$(nativepath "${testdir}/server.crt")")
            tls+=(--key "$(nativepath "${testdir}/server.key")")
            shift
            ;;
        --log)
            log=$2
            shift 2
            ;;
        --env)
            envs+=("$2")
            shift 2
            ;;
        --)
            shift
            break
            ;;
        *) break ;;
        esac
    done

    test -n "${SRV_PYTHON:-}" ||
        SRV_PYTHON=$(find_python) || skip "python3 not found"
    test -n "$log" || log="${tmpdir:?no tmpdir and no --log}/server.log"
    SRV_LOG=$log
    : >"$SRV_LOG"

    # local-server.py runs native under wsl2: the shim never converts a path
    # inside a value, and find_python's .exe fallback goes round it entirely.
    local wslenv=() names='' e
    if test "$(suite_backend)" = wsl2 && test ${#envs[@]} -gt 0; then
        for e in "${!envs[@]}"; do
            names="${names:+$names:}${envs[$e]%%=*}"
            envs[e]="${envs[$e]%%=*}=$(nativepath "${envs[$e]#*=}")"
        done
        wslenv=("WSLENV=${WSLENV:+$WSLENV:}$names")
    fi

    # Stdin off the terminal: run_with_timeout toggles job control, and a
    # background job that touches the tty is stopped with SIGTTIN. Append, so
    # emptying the log leaves no NUL gap, which BSD awk reads as an empty line.
    env ${wslenv[@]+"${wslenv[@]}"} ${envs[@]+"${envs[@]}"} "$SRV_PYTHON" \
        "$(nativepath "${testdir}/local-server.py")" \
        --root "$(nativepath "$root")" ${tls[@]+"${tls[@]}"} "$@" \
        >>"$SRV_LOG" 2>&1 </dev/null &
    SRV_PID=$!
    SRV_PIDS+=("$SRV_PID")
    cleanup_push local_server_reap "$((${#SRV_PIDS[@]} - 1))"

    SRV_PORT=$(discover_server_port "$SRV_LOG" "$SRV_PID") ||
        fail "local-server did not come up: $(<"$SRV_LOG")"
    # shellcheck disable=SC2034 # set here for the caller, not used here
    BASEURL="${scheme}://127.0.0.1:${SRV_PORT}"
}

# Run httrack against the local server, returning its exit status. Carries the
# backstops most of these tests lacked: a --max-time cap (skipped when the caller
# sets its own) and a watchdog above it, so a wedge outliving the engine limit
# reds the test instead of the 45-minute CI timeout.
# Options, ahead of any httrack argument; -- ends them:
#   --log FILE     crawl output (default: a temp file, shown only on a wedge)
#   --stdin FILE   what the engine reads on stdin, for a test answering an
#                  interactive prompt; the word "closed" hands it no descriptor
#                  at all. Redirecting the local_crawl call instead does not
#                  reach the engine (#1258).
local_crawl() {
    local deadline log='' stdin=() arg rc=0
    deadline=$(crawl_deadline)
    while test $# -gt 0; do
        case $1 in
        --log)
            log=$2
            shift 2
            ;;
        --stdin)
            stdin=(--stdin "$2")
            shift 2
            ;;
        --)
            shift
            break
            ;;
        *) break ;;
        esac
    done

    local args=("--max-time=$CRAWL_MAX_TIME")
    for arg in "$@"; do
        case $arg in --max-time | --max-time=*) args=() ;; esac
    done
    args+=("$@")

    # Keep a log even without --log, because a wedge's stack lands there.
    local own=''
    if test -z "$log"; then
        log=/dev/null
        own=$(mktemp "${TMPDIR:-/tmp}/httrack_crawl.XXXXXX") && log=$own || own=
    fi
    run_with_timeout ${stdin[@]+"${stdin[@]}"} "$deadline" httrack "${args[@]}" \
        >"$log" 2>&1 || rc=$?
    test "$rc" -ne 124 || dump_file "$log"
    test -z "$own" || rm -f "$log"
    test "$rc" -ne 124 || fail "crawl watchdog fired after ${deadline}s"
    return "$rc"
}

# What a run reported doing to the files the previous mirror had, out of
# hts-changes.json: assert_purged true|false OUTDIR.
assert_purged() {
    local want="$1" json="${2}/hts-changes.json"
    grep -q "\"purged\": ${want}" "$json" ||
        fail "expected \"purged\": ${want} in $(<"$json")"
}

# assert_alive FILE MARKER: still mirrored, and still the body we mirrored.
assert_alive() {
    test -s "$1" || fail "$1 is gone"
    grep -q "$2" "$1" || fail "$1 no longer carries ${2}"
}

# assert_logged OUTDIR PATTERN WHAT: the premise a shape rests on, in the log.
assert_logged() {
    local log="${1}/hts-log.txt"
    grep -qE "$2" "$log" || fail "${3}: $(<"$log")"
}

# assert_gave_up OUTDIR URLPATH: the link really did exhaust its retries on a
# transport failure, not on an answered error.
assert_gave_up() {
    assert_logged "$1" "Error:.*\\(-[0-9]+\\).*at link .*${2}" \
        "no transport failure gave up on ${2}"
}

# mtime FILE: modification time in whole seconds, the coarsest resolution any
# filesystem the engine runs on keeps.
mtime() {
    stat -c '%Y' "$1" 2>/dev/null || stat -f '%m' "$1"
}

# assert_lockrule_selftest abortlock|stoplock runs the lock rule self-test for
# 436 and 459. It owns its directory, because one arm leaves it read-only.
assert_lockrule_selftest() {
    local tag=$1 dir st_out coverage subsecond
    dir=$(mktemp -d "${TMPDIR:-/tmp}/httrack_${tag}.XXXXXX") ||
        fail "cannot make a directory for the ${tag} self-test"
    cleanup_push rm -rf "$dir"
    cleanup_push chmod -R u+w "$dir"
    # mktemp gives 0700, which the unprivileged euid the self-test borrows on a
    # root runner cannot walk through.
    chmod 0755 "$dir"

    printf '[the rule itself] ..\t'
    st_out=$(httrack -O "${dir}/st" "-#test=${tag}" \
        "$(nativepath "${dir}/rule")" 2>&1) ||
        fail "the rule self-test exited non-zero: ${st_out}"
    case "$st_out" in
    *"${tag} self-test: OK"*) ;;
    *) fail "the rule self-test did not report OK: ${st_out}" ;;
    esac
    # Nothing portable makes a delete fail, so that arm names what covered it
    # here rather than skipping in silence.
    coverage=$(printf '%s\n' "$st_out" | command grep 'undeletable request: ') ||
        fail "the rule self-test said nothing about an undeletable request"
    subsecond=$(printf '%s\n' "$st_out" | command grep 'same-second request: ') ||
        fail "the rule self-test said nothing about a same-second request"
    echo "OK (${coverage#*: }, ${subsecond#*request: })"
}

# Ask a running engine for something by dropping NAME in its output directory.
# A bare redirect there reports ENOENT for three reasons a caller cannot separate.
write_lock_request() { # write_lock_request DIR NAME PID
    local dir=$1 name=$2 pid=$3 gone='' up=$1
    local try max_tries=30 went='' staged="${1}/${2}.staged"
    # drvfs refuses a write into a directory it still holds (#1639), so retry.
    # It can also refuse a write that landed (#1712), so only the staging file
    # going away proves the move.
    for try in $(seq 1 "$max_tries"); do
        test "$try" -eq 1 || sleep 0.1
        # The shell reports a failing redirect before it applies the 2>/dev/null
        # beside it (#1637).
        if { : >"$staged"; } 2>/dev/null || test -f "$staged"; then
            # mv puts the staged file INSIDE a directory sitting where the
            # request goes, so that refusal is left to the retry.
            if test ! -d "${dir}/${name}"; then
                mv -f "$staged" "${dir}/${name}" 2>/dev/null || true
            fi
            if test ! -e "$staged"; then
                # Loud, so a retried write stays countable in the uploaded test log.
                test "$try" -eq 1 ||
                    echo "write_lock_request: ${dir} took ${try} tries to accept ${name} (#1639)" >&2
                return 0
            fi
        fi
        if test "$try" -eq 1; then
            kill -0 "$pid" 2>/dev/null ||
                fail "the engine exited before it could be asked for ${name}"
        else
            # Read at the failure and latched, because a directory already back
            # by the time the walk below stats it would read as a refusal.
            test -d "$dir" || {
                went=1
                break
            }
        fi
    done
    # It walks up because the path crosses the driver's TMPDIR, the test's
    # mktemp directory and the crawl output (#1639). The last two arms only
    # bound it, since a relative path ends at the cwd and an absolute one at the
    # root.
    while test ! -d "$up"; do
        gone=$up
        case $up in
        */?*) up=${up%/*} ;;
        *)
            up=.
            break
            ;;
        esac
        test -n "$up" || up=/
    done
    test -z "$gone" ||
        fail "${gone} is gone (${up} survives) after ${try} tries: something removed it under a running test"
    test -z "$went" ||
        fail "${dir} went missing under a running test, and was back before the walk"
    fail "${name} could not be written into ${dir}, which is still there, after ${max_tries} tries"
}

# runslow_on_disk OUT NAME...: has the engine opened each /runslow/NAME.bin
# in OUT? Existence, not size, because stdio can hold the bytes until close.
runslow_on_disk() {
    local out=$1 f
    shift
    for f in "$@"; do
        test -e "${out}/127.0.0.1_${SRV_PORT}/runslow/${f}.bin" || return 1
    done
}

# wait_until for a condition only a live engine can reach, so an engine that
# died is named, not blamed for missing the request. Liveness is read before the
# condition, so one the engine satisfies as it exits is still taken.
wait_until_still_running() { # wait_until_still_running CONDITION MESSAGE PID
    local cond=$1 msg=$2 pid=$3 alive
    for _ in $(seq 1 300); do
        alive=1
        kill -0 "$pid" 2>/dev/null || alive=
        if eval "$cond"; then return 0; fi
        test -n "$alive" ||
            fail "the engine exited first, so it never reached: ${msg}"
        sleep 0.1
    done
    fail "$msg"
}

# Run httrack ARGS in the background, send SIG once the server holds the
# request (MARK is written), then let the server answer (RELEASE). Sets
# held_rc to httrack's exit status. crawlpid names it meanwhile, for cleanup.
# shellcheck disable=SC2034 # held_rc is set here for the caller
stop_while_held() { # stop_while_held SIG MARK RELEASE LOG ARGS...
    local sig=$1 mark=$2 release=$3 log=$4
    shift 4
    rm -f "$mark" "$release"
    httrack "$@" >"$log" 2>&1 &
    crawlpid=$!
    wait_until_still_running "test -s '$mark'" \
        "the server never got the request" "$crawlpid"
    kill "-${sig}" "$crawlpid"
    wait_until_still_running "grep -qE 'Exit requested|Finishing pending' '$log'" \
        "SIG${sig} never reached httrack" "$crawlpid"
    : >"$release"
    held_rc=0
    wait_bounded "$crawlpid" 30 || held_rc=$?
    crawlpid=
}

# Wait for mirrorverdict's first stop, then check the transfer outlives it, so
# the second stop is the one that cuts.
await_first_stop() { # await_first_stop PID REPLYFILE
    local pid=$1 reply=$2
    wait_until_still_running "grep -q '^finish: requested\$' '$reply'" \
        "the first stop was never pushed" "$pid"
    poll_wait 3
    kill -0 "$pid" 2>/dev/null ||
        fail "the first stop ended the transfer: $(<"$reply")"
}

# --control: run httrack ARGS in the background, reading commands from CTL and
# mirroring into OUT, and wait for its control_ready line. Sets crawlpid, for
# the caller's cleanup, and CONTROL_EVENTS.
control_start() { # control_start OUT CTL ARGS...
    local out=$1 ctl=$2
    shift 2
    mkdir -p "$out"
    CONTROL_EVENTS="${out}/hts-events.jsonl"
    httrack --control "$(nativepath "$ctl")" -O "$(nativepath "$out")" "$@" \
        >"${out}.log" 2>&1 &
    crawlpid=$!
    wait_until_still_running \
        "grep -q '\"event\":\"control_ready\"' '$CONTROL_EVENTS' 2>/dev/null" \
        "no control_ready line in ${CONTROL_EVENTS}" "$crawlpid"
}

# Append the command LINEs to CTL in one write, so the engine reads them all
# at once. Bash's printf writes each line on its own, so cat does the write.
control_send() { # control_send CTL LINE...
    local ctl=$1 lines
    shift
    lines=$(printf '%s\n' "$@")
    cat >>"$ctl" <<<"$lines"
}

# Wait for the reply to ID, written as JSON ("p1" or 7), and set CONTROL_REPLY
# to its line. It reads the crawlpid and CONTROL_EVENTS control_start set.
# shellcheck disable=SC2034 # CONTROL_REPLY is set here for the caller
control_await() { # control_await ID
    local key="\"event\":\"reply\",\"id\":$1,"
    wait_until_still_running "grep -qF '$key' '$CONTROL_EVENTS'" \
        "no reply to id $1 in $(cat "$CONTROL_EVENTS")" "$crawlpid"
    CONTROL_REPLY=$(grep -F "$key" "$CONTROL_EVENTS")
}

# Wait for the event line holding the fixed string KEY, and set CONTROL_EVENT
# to it.
control_await_event() { # control_await_event KEY
    control_await_count "$1" 1
}

# Wait until N event lines hold the fixed string KEY, and set CONTROL_EVENT to
# the last of them.
# shellcheck disable=SC2034 # CONTROL_EVENT is set here for the caller
control_await_count() { # control_await_count KEY N
    wait_until_still_running \
        "test \$(grep -acF '$1' '$CONTROL_EVENTS' || true) -ge $2" \
        "not $2 lines with $1 in $(cat "$CONTROL_EVENTS")" "$crawlpid"
    CONTROL_EVENT=$(grep -F "$1" "$CONTROL_EVENTS" | tail -n 1)
}

# Print the last number FIELD holds in the JSON line LINE.
json_num() { # json_num FIELD LINE
    local v
    v=$(sed -n "s/.*\"$1\":\([0-9]*\)[,}].*/\1/p" <<<"$2")
    test -n "$v" || fail "no $1 in $2"
    printf '%s\n' "$v"
}

# Check that no GET reaches the test server for a second and a half.
assert_held() { # assert_held LABEL
    local held
    held=$(count_matching_lines '"GET ' "$SRV_LOG")
    sleep 1.5
    test "$(count_matching_lines '"GET ' "$SRV_LOG")" = "$held" ||
        fail "$1: requests went out while paused: $(<"$SRV_LOG")"
}

# Wait for the applied event of ID, as control_await does, check it is the
# only one, and set CONTROL_APPLIED to its line.
# shellcheck disable=SC2034 # CONTROL_APPLIED is set here for the caller
control_await_applied() { # control_await_applied ID
    local key="\"event\":\"applied\",\"id\":$1," n
    wait_until_still_running "grep -qF '$key' '$CONTROL_EVENTS'" \
        "no applied event for id $1 in $(cat "$CONTROL_EVENTS")" "$crawlpid"
    CONTROL_APPLIED=$(grep -F "$key" "$CONTROL_EVENTS")
    n=$(grep -acF "$key" "$CONTROL_EVENTS" || true)
    test "$n" = 1 || fail "${n} applied events for id $1: ${CONTROL_APPLIED}"
}

# Page fixtures. A PAGE is a file name, with .html added unless it has a
# suffix. Each check below adds a wrong page to FIXTURE_BAD and shows its
# bytes, and fixture_check fails naming them all.
FIXTURE_BAD=
FIXTURE_WANT=

fixture_file() { case $1 in *.*) echo "$1" ;; *) echo "$1.html" ;; esac }

fixture_index() { # fixture_index PAGE...: print a link to each PAGE
    local p
    for p; do
        p=$(fixture_file "$p")
        printf '<a href="%s">%s</a>\n' "$p" "$p"
    done
}

fixture_cmp() { # fixture_cmp NAME WANTFILE GOTFILE
    cmp -s "$2" "$3" && return 0
    echo "$1: got $(od -An -c "$3"), want $(od -An -c "$2")" >&2
    FIXTURE_BAD="$FIXTURE_BAD $1"
}

fixture_unchanged() { # fixture_unchanged ROOT MIRROR PAGE...: saved as served
    local root=$1 mir=$2 p
    shift 2
    for p; do
        p=$(fixture_file "$p")
        fixture_cmp "$p" "$root/$p" "$mir/$p"
    done
}

fixture_expect() { # fixture_expect MIRROR PAGE BODY: saved as printf %b BODY
    local p
    p=$(fixture_file "$2")
    if [ -z "$FIXTURE_WANT" ]; then
        FIXTURE_WANT=$(mktemp "${TMPDIR:-/tmp}/httrack_want.XXXXXX")
        cleanup_push rm -f "$FIXTURE_WANT"
    fi
    printf '%b' "$3" >"$FIXTURE_WANT"
    fixture_cmp "$p" "$FIXTURE_WANT" "$1/$p"
}

fixture_has() { # fixture_has TEXT MIRROR PAGE...: each saved page holds TEXT
    local text=$1 mir=$2 p
    shift 2
    for p; do
        p=$(fixture_file "$p")
        grep -qF "$text" "$mir/$p" && continue
        echo "$p: got $(od -An -c "$mir/$p")" >&2
        FIXTURE_BAD="$FIXTURE_BAD $p"
    done
}

fixture_check() { # fixture_check MESSAGE: fail if a page was wrong
    test -z "$FIXTURE_BAD" || fail "$1 on:$FIXTURE_BAD"
}
