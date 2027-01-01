#!/bin/bash
#
# Drives the offline test suite on the Windows runner (per-test budget, suite
# deadline, engine reaping, skip gate, wedge watchdog #795). $1 is the directory
# holding the built httrack.exe. Sourcing defines the helpers and drives nothing.

testdir=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=tests/testlib.sh
. "$testdir/testlib.sh"
# shellcheck source=tests/proclib.sh
. "$testdir/proclib.sh"

# Emit one GitHub annotation at level $1. The runner keeps only the first 10 of
# each level per step and drops the rest silently, so the level is a budget: pick
# one the step does not spend elsewhere. Led by a newline, since a command is only
# read at a line head. sed/awk, not ${v//p/r}: bash 3.2 cannot parse $'..' inside one.
ci_annotate() {
    local level=$1 title=$2 msg
    msg=$(printf '%s' "$3" | tr -d '\r' | sed 's/%/%25/g' |
        awk 'NR > 1 { printf "%%0A" } { printf "%s", $0 }' || true)
    printf '\n::%s title=%s::%s\n' "$level" "$title" "$msg"
}

# Classify test $1's outcome from what its worker left in results dir $2, into
# ci_outcome (pass, skip, fail, lost) and ci_rc. "lost" is a worker that died before
# writing any status: an infrastructure symptom, not a test result. Assigned, not
# printed: a fork per test costs tens of milliseconds under MSYS.
ci_rc='' ci_outcome=''
ci_read_outcome() {
    ci_rc=''
    # An empty .rc is a worker that died mid-write, never a status of 0.
    test ! -r "$2/$1.rc" || read -r ci_rc <"$2/$1.rc" || true
    case "$ci_rc" in
    0) ci_outcome=pass ;;
    77) ci_outcome=skip ;;
    '') ci_outcome=lost ;;
    *) ci_outcome=fail ;;
    esac
}

# How far test $1's vanished worker got, into ci_reason, read off the log it opened:
# wait -n reaps workers the pool can no longer name, so the wait status is gone.
ci_reason=''
ci_lost_reason() {
    if test ! -e "$1.log"; then
        ci_reason='no log at all: it died before opening one'
    elif test ! -s "$1.log"; then
        ci_reason='0-byte log: it died before its test wrote anything'
    else
        ci_reason='log written: it died after its test had run'
    fi
}

# Every LOST verdict in console log $1, one per line. Matched by the whole shape the
# suite prints: a test killed on its budget leaves its log mid-line, so its indented
# failure tail joins the next verdict onto itself, and a tail can quote the bare word.
ci_lost_verdicts() {
    awk '{
        while (match($0, /LOST [^ ]+ \(worker left no status;[^)]*\)/)) {
            print substr($0, RSTART, RLENGTH)
            $0 = substr($0, RSTART + RLENGTH)
        }
    }' "$1"
}

# The lost count the suite itself wrote into console log $1, empty when the console
# carries no tally. Anchored at the end of the line only, since an unterminated
# failure tail can carry a prefix onto it, and the last match wins.
ci_console_lost_tally() {
    tr -d '\r' <"$1" | awk '
        match($0, /ran=[0-9]+ pass=[0-9]+ fail=[0-9]+ skip=[0-9]+ lost=[0-9]+$/) {
            n = substr($0, RSTART, RLENGTH)
            sub(/.*lost=/, "", n)
        }
        END { print n }'
}

# Count the workers the suite lost in console log $1, and say so when it lost none:
# a silent step and a broken counter read alike (#1352). Nothing here may fail: the
# step runs under if:always() in an errexit shell, so a non-zero reds a healthy leg.
ci_report_lost_workers() {
    local log=$1 lost samples
    # -f as well as -r, because awk on a directory exits non-zero.
    if test ! -f "$log" || test ! -r "$log"; then
        echo "no console log at $log: lost workers not counted"
        return 0
    fi
    samples=$(ci_lost_verdicts "$log")
    lost=$(ci_console_lost_tally "$log")
    # No tally means the watchdog killed the step before the suite's own verdict,
    # which is the run this count exists for: take what it had printed by then.
    test -n "$lost" || lost=$(printf '%s' "$samples" | awk 'NF { n++ } END { print n + 0 }')
    if test -n "${GITHUB_STEP_SUMMARY:-}"; then
        # A summary file the runner will not take is not a suite failure.
        printf '%s worker(s) lost with no status\n' "$lost" >>"$GITHUB_STEP_SUMMARY" 2>/dev/null ||
            echo "::warning::the lost-worker count did not reach the step summary"
    fi
    if test "$lost" -eq 0; then
        echo "no lost worker in $log"
    else
        # error, not warning: a leg that lost a worker is one to re-run.
        ci_annotate error "workers lost with no status" "$(
            printf '%s worker(s) died before reporting: re-run this leg, and see #1228\n' "$lost"
            test -z "$samples" || printf '%s\n' "$samples" | awk 'NR <= 3'
        )"
    fi
}

# Did test $1's own log catch WSL2 losing its interop channel (#1672)? Matched past
# the line's prefix, "init:" on the imported rootfs and "WSL (pid)" on a store
# build. Each test's own log, since the console carries other failures' tails.
ci_test_lost_interop() { # ci_test_lost_interop TEST
    test -f "$1.log" && grep -q 'ERROR: UtilAcceptVsock' "$1.log"
}

# The verdict on the failing tests named in $@, printed as annotations. Returns 3
# where every one of their logs carries WSL2's interop error, because the exe never
# launched under those, and 1 otherwise (#1672). The failures are named either way,
# so an outage never hides one.
ci_failure_verdict() { # ci_failure_verdict TEST...
    local t real='' interop=''
    for t in "$@"; do
        if ci_test_lost_interop "$t"; then
            interop="$interop $t"
        else
            real="$real $t"
        fi
    done
    echo "::error::failing: $*"
    test -z "$interop" ||
        echo "::error::re-run this leg: WSL2 lost its interop channel under:$interop"
    test -n "$real" || return 3
    return 1
}

# End a wedged suite before its runner dies and loses its log (#795). It stays
# quiet for $1s, then names the test in flight from $3 every $2s. It kills $5
# once $3 has been static for $4s, or $6s in (0: never) to beat the workflow
# timeout (#1126). Keep $4 above the per-test timeout. hb_now assigns hb_time
# rather than printing, so reading the clock forks nothing. The unit test
# overrides hb_now with a virtual clock.
hb_time=0
hb_now() { hb_time=$SECONDS; }

# Seconds the launch below waits for the marker. Overridable for the unit test.
ci_watchdog_wait=${ci_watchdog_wait:-30}

# True once the launched interpreter has announced itself.
ci_watchdog_spoke() { grep -q '^watchdog ready$' watchdog.log; }

# Start the off-box telemetry over the progress log $1, setting ci_watchdog_pid;
# return 1 with no PowerShell available. Forks nothing and kills nothing, so it
# reports where the heartbeat below cannot (#795).
ci_start_native_watchdog() {
    local progress=$1 ps1 c exe='' waited=0
    ps1="$testdir/ci-windows-watchdog.ps1"
    test -r "$ps1" || return 1
    for c in pwsh powershell.exe; do
        if command -v "$c" >/dev/null 2>&1; then
            exe=$c
            break
        fi
    done
    test -n "$exe" || return 1
    # Never the step's stdout: a background holder of that pipe keeps the step
    # open past the suite (#949), and tests/*.log reaches the artifact anyway.
    : >watchdog.log
    WATCHDOG_TOKEN="${ci_watchdog_token:-}" \
        "$exe" -NoProfile -NonInteractive -ExecutionPolicy Bypass \
        -File "$(nativepath "$ps1")" \
        -ProgressLog "$(nativepath "$progress")" \
        >>watchdog.log 2>&1 &
    ci_watchdog_pid=$!
    # Beside the log it holds open: a caller in another subshell has no other way
    # to reap this process, and one that outlives its parent writes forever into
    # a log the teardown has already unlinked.
    echo "$ci_watchdog_pid" >watchdog.pid
    # $! comes from the fork, not the exec: wait for it to actually speak.
    while test "$waited" -lt "$ci_watchdog_wait"; do
        ci_watchdog_spoke && return 0
        kill -0 "$ci_watchdog_pid" 2>/dev/null || break
        sleep 1
        waited=$((waited + 1))
    done
    # A child that spoke and exited mid-poll still launched (#1321).
    ci_watchdog_spoke && return 0
    ci_reap_recorded_watchdog "$PWD"
    ci_watchdog_pid=''
    return 1
}

# Kill the watchdog recorded under $1 (default: here) and forget it. The only
# killer, so that a record left behind cannot name a pid the host has since
# handed to a stranger.
ci_reap_recorded_watchdog() {
    local dir=${1:-.} pid=''
    test -r "$dir/watchdog.pid" || return 0
    read -r pid <"$dir/watchdog.pid" || pid=''
    rm -f "$dir/watchdog.pid"
    # 0 and 1 rejected too: kill -9 0 signals the caller's own process group,
    # and a torn write can leave a digit prefix of the real pid.
    case $pid in '' | 0 | 1 | *[!0-9]*) return 0 ;; esac
    kill_pid "$pid"
}

# End the step, announcing $2 first: the kill runs no EXIT trap, so an unexplained
# death is all the log would otherwise hold.
ci_heartbeat_kill() {
    local main=$1 winpid winimage
    ci_annotate error "suite watchdog" "$2"
    # Ahead of the kill, which runs no EXIT trap: an orphan would outlive the
    # step and overwrite its last status with a frozen tail.
    ci_reap_recorded_watchdog "$PWD"
    # Read before the two kills below, which would leave the winpid naming
    # whoever Windows hands the number to next (#1228).
    win_capture "$main"
    winpid=$WIN_PID winimage=$WIN_IMAGE
    # Direct first: kill_tree may reap this watchdog before its own root (#953).
    kill_pid "$main"
    kill_tree "$main" "$winpid" "$winimage"
}

ci_suite_heartbeat() {
    local quiet=$1 every=$2 progress=$3 stuck=$4 main=$5 hard=${6:-0}
    local tick=$2 begin now line said moved last=''
    # The clock is read each tick, because starvation makes sleeps overshoot.
    test "$tick" -le 30 || tick=30
    hb_now
    begin=$hb_time said=$begin moved=$begin
    while :; do
        # Guarded: a tick that cannot exec returns 127, and under the caller's errexit a
        # bare failure would end the watchdog in silence (#1038).
        sleep "$tick" >/dev/null 2>&1 || : # holds no stdout: the caller's trap orphans it
        hb_now
        now=$hb_time
        # Guarded, because under errexit a failing substitution ends this.
        line=$(tail -n 1 "$progress" 2>/dev/null || true)
        test "$line" = "$last" || { last=$line moved=$now; }
        # Ahead of the quiet window, which only delays the staticness verdict: a
        # cap that inherited that delay could not be set below it.
        if test "$hard" -gt 0 && test $((now - begin)) -ge "$hard"; then
            ci_heartbeat_kill "$main" \
                "killing the step: ${hard}s cap reached, in flight: $last"
            return 0
        fi
        test $((now - begin)) -ge "$quiet" || continue
        # Every tick, not on the annotation cadence, which would let a late wedge
        # outlive the step's own timeout before being caught.
        if test $((now - moved)) -ge "$stuck"; then
            ci_heartbeat_kill "$main" \
                "killing the step: $((now - moved))s without progress, in flight: $last"
            return 0
        fi
        test $((now - said)) -ge "$every" || continue
        said=$now
        # notice, not warning: reap_leftover_processes spends the warning budget.
        ci_annotate notice "suite still running" "$(
            printf '%ss elapsed, %ss without progress, in flight: %s\n' \
                "$((now - begin))" "$((now - moved))" "$last"
            list_stray_processes 0 named | head -n 8
        )"
    done
}

# Every gate here exits 77, so pin the skips and floor the passes, or an
# all-skipped suite reports green. One name per line keeps branches apart.
# footer-overflow, purge-longpath and purge-split-tail skip on Windows (need a
# path past MAX_PATH);
# webdav-default and proxytrack-quiet read proxytrack's console through a pty,
# which Windows Python does not build;
# badmtime needs a filesystem that stores an mtime past gmtime's range;
# single-file-gui and holdport drive htsserver, which this job does not build;
# update-304-leak and cmdline-leak need a LeakSanitizer build, which MSVC has no
# equivalent of;
# crash-symbolize and backtrace-empty need backtrace(), which Windows has no
# equivalent of;
# crash-live-worker reads the POSIX fatal handler's own report;
# crash-announce needs the -#c kinds, and no MSVC project defines HTS_CRASH_TEST,
# so the whole option compiles out here;
# string-oom drives a helper binary that only the automake build produces;
# datadir-ospath copies the unwrapped binary the automake build leaves in .libs,
# and needs the loader variable libtool picked, neither of which this job has;
# link-control-bytes names its fixtures with the raw control bytes the requests
# decode back to, which NTFS refuses;
# relative-link-case needs a/ and A/ to be two folders, which NTFS folds into one;
# memresume, repaircache and resume-recovery interrupt pass 1 with a signal
# MSYS cannot deliver to a native exe;
# ftp-deadhost-interrupt, ftp-sigterm, abort-purge, signal-receive,
# stop-keeps-type, ftp-stop-window and robots-wait-sigterm need that same
# signal (deadhost's --timeout half runs as 245, abort-purge's --max-time half
# as 268);
# close-once, ftp-cancel-closes-sockets, threadattr-leak, maxtime-dns-stall and
# dns-nonblocking interpose through LD_PRELOAD, which MSYS has no equivalent
# for, and this job sets no interposer's path;
# engine-install-paths reads the compiled-in POSIX install paths, which this job
# has no equivalent of;
# build-features compares the feature reporter against the automake config.h,
# which the MSVC build does not produce;
# engine-wizard-eof drives the wizard through a pty, and Windows builds Python
# with neither pty nor os.fork;
# stop-keeps-resume drives the stop through an LD_PRELOAD shim, which Windows
# has no equivalent for;
# sigint-keeps-resume sends a real SIGINT, which neither shell can deliver to a
# native httrack.exe;
# isalive-openfail holds its trigger file by making a directory read-only,
# which Windows does not enforce, so the test's own probe declines and it
# skips itself;
# mirror-completed drives a helper binary that only the automake build produces,
# so MIRRORVERDICT_BIN is unset here and the test skips itself. copyopt-caps-logged
# and linkfailed-hook drive the same helper, as do ftp-cancel-not-failure,
# second-stop-cuts, stop-during-start-wait, challenge-hook,
# mirror-outcome-reuse, robots-wait-callbacks, challenge-target and
# quit-in-probe-wait.
# transfer-poll, cancel-transfer, live-login and pause-holds-requests drive a
# helper binary too, so
# TRANSFERPOLL_BIN is unset and they skip themselves.
# chunked-oom starves the receive buffer with RLIMIT_AS, which Windows does not
# enforce, so the test skips itself.
# local-mptcp asks for Multipath TCP, which Windows has no protocol for, so
# have_feature answers 0 and the test skips itself.
# engine-usercommand replays each -V expansion through a POSIX shell, and a
# native engine quotes for cmd.exe instead, where a backtick inside "..." is
# inert but the replaying bash runs it.
# signal-handlers raises SIGCHLD, SIGPIPE, SIGTERM and SIGINT at the engine,
# and Windows has a disposition for none of that set.
# engine-sigterm-noatexit forks a child per case and raises SIGINT at it, and
# Windows has neither fork() nor that disposition.
# private-run-files checks POSIX file modes, which Windows does not have.
# coded-reply-mode checks POSIX file modes too.
# fd-setsize tests the POSIX fd_set ceiling, and a Winsock fd_set has none.
# syscall-trim traces the engine with strace, which only a Linux engine has.
# connect-sync-fallback needs addresses that fail a connect at once, and nobody
# has measured which ones Winsock fails that way.
# mirror-path-too-long checks a limit exact to the byte, and both shells rewrite
# the path it builds into a native one of another length.
# postfile-wire reads its request back through a socketpair, which Winsock lacks.
# engine-mono compiles a probe against the automake build tree, which this job lacks.
# engine-abi-check builds a front end against the automake build tree too.
# warc-diskfull points the archive at an MSYS symlink to /dev/full, which a
# native binary reads as a plain file.
# zipclose-diskfull caps the file size with ulimit -f, which Windows lacks.
# local-sandbox needs Landlock or unveil, which Windows lacks.
# local-file-links serves a page linking a POSIX path.
# control-private-address runs on Linux only.
# local-long-link-log saves pages 341 directories down, past MAX_PATH.
# proxy-url-long-query needs a 788-byte save name, which MAX_PATH cuts.
# clean-urls-crawl expects ':' and '~' kept in names, which Windows forbids.
# engine-tag-read-oracle hands POSIX paths to python, which a Windows python
# cannot open.
# local-update-purge-device-names needs a file named com1.bin, which Windows
# reads as a device.
expected_skips_msys="01_engine-usercommand.test
2545_local-mirror-path-too-long.test
01_engine-footer-overflow.test
253_local-ftp-close-once.test
890_local-ftp-cancel-closes-sockets.test
113_engine-threadattr-leak.test
527_local-maxtime-dns-stall.test
2415_local-dns-nonblocking.test
100_local-purge-longpath.test
553_local-purge-split-tail.test
158_local-link-control-bytes.test
2789_local-relative-link-case.test
114_local-update-304-leak.test
283_engine-cmdline-leak.test
2428_local-connect-sync-fallback.test
120_local-proxytrack-webdav-default.test
143_engine-backtrace-empty.test
152_engine-string-oom.test
153_local-proxytrack-quiet.test
215_engine-datadir-ospath.test
243_local-ftp-deadhost-interrupt.test
255_local-ftp-sigterm.test
261_local-abort-purge.test
262_local-signal-receive.test
2795_local-stop-keeps-type.test
263_local-ftp-stop-window.test
235_local-resume-recovery.test
48_local-crange-memresume.test
71_local-crange-repaircache.test
80_engine-crash-symbolize.test
468_engine-crash-live-worker.test
471_engine-sigpipe.test
504_engine-signal-handlers.test
517_engine-sigterm-noatexit.test
472_local-isalive-openfail.test
01_engine-crash-announce.test
88_local-proxytrack-badmtime.test
241_local-single-file-gui.test
288_testlib-holdport.test
350_local-diskfull-abort.test
352_engine-filesave-diskfull.test
2584_local-warc-diskfull.test
2654_local-zipclose-diskfull.test
2595_engine-mono.test
2694_engine-abi-check.test
355_local-write-error-not-eof.test
377_engine-install-paths.test
398_engine-build-features.test
424_engine-wizard-eof.test
444_local-stop-keeps-resume.test
451_local-sigint-keeps-resume.test
465_local-mirror-completed.test
2676_local-transfer-poll.test
2688_local-cancel-transfer.test
2814_local-live-login.test
2678_local-copyopt-caps-logged.test
2684_local-linkfailed-hook.test
2812_local-challenge-hook.test
2817_local-mirror-outcome-reuse.test
2831_local-robots-wait-callbacks.test
2844_local-challenge-target.test
3193_local-quit-in-probe-wait.test
3108_local-update-purge-device-names.test
481_local-chunked-oom.test
494_local-mptcp.test
01_engine-mptcp.test
658_local-private-run-files.test
718_local-fd-setsize.test
2371_local-syscall-trim.test
2542_engine-postfile-wire.test
2664_local-sandbox.test
2699_local-file-links.test
2700_engine-postfile-name.test
2702_local-cancel-socket-wait.test
2703_local-ftp-cancel-not-failure.test
2706_local-second-stop-cuts.test
2810_local-stop-during-start-wait.test
2815_local-pause-holds-requests.test
2830_local-robots-wait-sigterm.test
2835_local-control-private-address.test
2861_local-coded-reply-mode.test
2864_local-long-link-log.test
2908_local-proxy-url-long-query.test
2787_local-clean-urls-crawl.test
01_engine-tag-read-oracle.test"

# This list comes from windows-build run 33927128153 and is written out, so a
# name leaving the msys list must be a visible edit here too.
# The reasons above apply. 294 also skips itself, because its wizard spins on a
# stdin the Linux shell owns across interop.
# isalive-openfail holds its trigger file by making a directory read-only,
# which Windows does not enforce, so the test's own probe declines and it
# skips itself.
# mirror-completed drives a helper binary that only the automake build produces,
# so MIRRORVERDICT_BIN is unset here and the test skips itself. copyopt-caps-logged
# and linkfailed-hook drive the same helper, as do ftp-cancel-not-failure,
# second-stop-cuts, stop-during-start-wait, challenge-hook,
# mirror-outcome-reuse, robots-wait-callbacks, challenge-target and
# quit-in-probe-wait.
# transfer-poll, cancel-transfer, live-login and pause-holds-requests drive a
# helper binary too, so
# TRANSFERPOLL_BIN is unset and they skip themselves.
# chunked-oom starves the receive buffer with RLIMIT_AS, which Windows does not
# enforce, so the test skips itself.
# local-mptcp asks for Multipath TCP, which Windows has no protocol for, so
# have_feature answers 0 and the test skips itself.
# engine-usercommand replays each -V expansion through a POSIX shell, and a
# native engine quotes for cmd.exe instead, where a backtick inside "..." is
# inert but the replaying bash runs it.
# engine-sigterm-noatexit forks a child per case and raises SIGINT at it, and
# Windows has neither fork() nor that disposition.
# private-run-files checks POSIX file modes, which Windows does not have.
# coded-reply-mode checks POSIX file modes too.
# fd-setsize tests the POSIX fd_set ceiling, and a Winsock fd_set has none.
# syscall-trim traces the engine with strace, which only a Linux engine has.
# connect-sync-fallback needs addresses that fail a connect at once, and nobody
# has measured which ones Winsock fails that way.
# mirror-path-too-long checks a limit exact to the byte, and both shells rewrite
# the path it builds into a native one of another length.
# postfile-wire reads its request back through a socketpair, which Winsock lacks.
# engine-mono compiles a probe against the automake build tree, which this job lacks.
# engine-abi-check builds a front end against the automake build tree too.
# zipclose-diskfull caps the file size with ulimit -f, which Windows lacks.
# local-sandbox needs Landlock or unveil, which Windows lacks.
# local-file-links serves a page linking a POSIX path.
# control-private-address runs on Linux only.
# local-long-link-log saves pages 341 directories down, past MAX_PATH.
# proxy-url-long-query needs a 788-byte save name, which MAX_PATH cuts.
# clean-urls-crawl expects ':' and '~' kept in names, which Windows forbids.
# engine-tag-read-oracle hands POSIX paths to python, which a Windows python
# cannot open.
# local-update-purge-device-names needs a file named com1.bin, which Windows
# reads as a device.
expected_skips_wsl2="01_engine-usercommand.test
2545_local-mirror-path-too-long.test
01_engine-footer-overflow.test
253_local-ftp-close-once.test
890_local-ftp-cancel-closes-sockets.test
113_engine-threadattr-leak.test
527_local-maxtime-dns-stall.test
2415_local-dns-nonblocking.test
100_local-purge-longpath.test
553_local-purge-split-tail.test
158_local-link-control-bytes.test
2789_local-relative-link-case.test
114_local-update-304-leak.test
283_engine-cmdline-leak.test
2428_local-connect-sync-fallback.test
120_local-proxytrack-webdav-default.test
143_engine-backtrace-empty.test
152_engine-string-oom.test
153_local-proxytrack-quiet.test
215_engine-datadir-ospath.test
243_local-ftp-deadhost-interrupt.test
255_local-ftp-sigterm.test
261_local-abort-purge.test
262_local-signal-receive.test
2795_local-stop-keeps-type.test
263_local-ftp-stop-window.test
235_local-resume-recovery.test
48_local-crange-memresume.test
71_local-crange-repaircache.test
80_engine-crash-symbolize.test
468_engine-crash-live-worker.test
471_engine-sigpipe.test
504_engine-signal-handlers.test
517_engine-sigterm-noatexit.test
472_local-isalive-openfail.test
01_engine-crash-announce.test
88_local-proxytrack-badmtime.test
241_local-single-file-gui.test
288_testlib-holdport.test
350_local-diskfull-abort.test
352_engine-filesave-diskfull.test
2584_local-warc-diskfull.test
2654_local-zipclose-diskfull.test
2595_engine-mono.test
2694_engine-abi-check.test
355_local-write-error-not-eof.test
377_engine-install-paths.test
398_engine-build-features.test
424_engine-wizard-eof.test
444_local-stop-keeps-resume.test
451_local-sigint-keeps-resume.test
465_local-mirror-completed.test
2676_local-transfer-poll.test
2688_local-cancel-transfer.test
2814_local-live-login.test
2678_local-copyopt-caps-logged.test
2684_local-linkfailed-hook.test
2812_local-challenge-hook.test
2817_local-mirror-outcome-reuse.test
2831_local-robots-wait-callbacks.test
2844_local-challenge-target.test
3193_local-quit-in-probe-wait.test
3108_local-update-purge-device-names.test
294_local-wizard-eof.test
481_local-chunked-oom.test
494_local-mptcp.test
01_engine-mptcp.test
658_local-private-run-files.test
718_local-fd-setsize.test
2371_local-syscall-trim.test
2542_engine-postfile-wire.test
2664_local-sandbox.test
2699_local-file-links.test
2700_engine-postfile-name.test
2702_local-cancel-socket-wait.test
2703_local-ftp-cancel-not-failure.test
2706_local-second-stop-cuts.test
2810_local-stop-during-start-wait.test
2815_local-pause-holds-requests.test
2830_local-robots-wait-sigterm.test
2835_local-control-private-address.test
2861_local-coded-reply-mode.test
2864_local-long-link-log.test
2908_local-proxy-url-long-query.test
2787_local-clean-urls-crawl.test
01_engine-tag-read-oracle.test"

# Sets ci_skip_list to the pinned skip set for backend $1, failing loudly if
# there is none: an unknown backend must never fall back to an empty list,
# which would make any skip look expected. Only wsl2 runs in CI now, so the msys
# set is what a hand run from Git Bash is held to and nothing re-checks it.
ci_skip_list=''
ci_expected_skips_for_backend() {
    case "$1" in
    msys) ci_skip_list=$expected_skips_msys ;;
    wsl2) ci_skip_list=$expected_skips_wsl2 ;;
    *)
        echo "::error::no expected-skip list for backend '$1'"
        return 1
        ;;
    esac
}

# Expand the label:pattern arguments into ci_tests, each test once, and list the
# ones a second pattern matched in ci_repeats. Scheduling a test twice gives two
# workers the same TMPDIR, and run_one_test removes it as it starts (#1639).
ci_tests=() ci_repeats=''
ci_expand_categories() {
    local c matched t seen=' '
    ci_tests=() ci_repeats=''
    shopt -s nullglob
    for c in "$@"; do
        # shellcheck disable=SC2206 # expanding the pattern is the point
        matched=(${c#*:})
        # Named, and before anything runs: left unexpanded the pattern reaches
        # test-timeout.sh literally and is counted as a test failing 127 (#952).
        if test -z "${matched[0]:-}"; then
            echo "::error::test category ${c%%:*} matched no tests (${c#*:})"
            shopt -u nullglob
            return 1
        fi
        for t in "${matched[@]}"; do
            case "$seen" in
            *" $t "*)
                ci_repeats="${ci_repeats}${ci_repeats:+ }$t"
                continue
                ;;
            esac
            seen="$seen$t "
            ci_tests+=("$t")
        done
    done
    shopt -u nullglob
    return 0
}

# Started first, so none of them is left running alone at the end of the pool.
ci_slowest=(226_watchdog-native.test 2786_local-clean-urls-redirect.test
    2800_local-run-outcome.test 2681_engine-check-option-parity.test
    2829_local-robots-recheck-new-host.test 2601_local-stats-period.test
    2804_local-manifest-stops.test 657_local-header-log-redact.test
    2801_local-run-exit-status.test 2781_local-manifest-maxsize.test
    95_local-sitemap.test 2788_local-clean-urls-update.test
    2380_local-spool-memory.test 2821_local-control-stale.test
    01_engine-cmdline.test 651_engine-cookie-jar-fidelity.test)

# Move the ci_slowest tests that ci_tests holds to its head, in ci_slowest order.
ci_slowest_first() {
    local s t head=() rest=()
    for s in "${ci_slowest[@]}"; do
        for t in ${ci_tests[@]+"${ci_tests[@]}"}; do
            test "$t" != "$s" || head+=("$t")
        done
    done
    for t in ${ci_tests[@]+"${ci_tests[@]}"}; do
        case " ${ci_slowest[*]} " in
        *" $t "*) ;;
        *) rest+=("$t") ;;
        esac
    done
    ci_tests=(${head[@]+"${head[@]}"} ${rest[@]+"${rest[@]}"})
}

# Only a direct run drives a suite. Asked of the shell, not derived from $0,
# which a caller can set to this very path (172_ci-windows-driver.test).
(return 0 2>/dev/null) && return 0

# Explicit now that this is a script; GitHub's "shell: bash" gave the step both.
set -euo pipefail
bin=${1:?usage: ci-windows-suite.sh <bindir>}
# The shell decides the default: this script drives the suite from MSYS today
# and from a WSL2 distro on the second leg, where the workflow sets it. Nothing
# can sniff wsl2, since that shell answers Linux like any other.
export HTTRACK_SUITE_BACKEND=${HTTRACK_SUITE_BACKEND:-msys}
export PATH="$bin:$PATH"

# WSL2 resolves a filename exactly, so every Windows program the tests name bare
# needs one, and a drvfs argument means nothing to a native exe. One shim per
# name does both; see tests/wsl2-exe-shim.sh. MSYS needs none of it, which is
# why the tests keep saying `httrack` and `taskkill` on both backends.
if test "$HTTRACK_SUITE_BACKEND" = wsl2; then
    shimdir=$PWD/.wsl2-shims
    rm -rf "$shimdir"
    mkdir -p "$shimdir"
    # Copied, not linked: the checkout's own mount may refuse to execute it.
    # python too: the tests invoke it directly, so without a shim it gets no
    # environment bridge and no path translation, which is what hid TZ from 386.
    for e in $ENGINE_EXES taskkill tasklist ping python3 python; do
        # No shim for an engine this build never produced: `command -v` is how
        # 241 and 288 find htsserver, and a shim answers for a missing exe.
        case " $ENGINE_EXES " in *" $e "*) test -f "$bin/$e.exe" || continue ;; esac
        # And no shim for an interpreter this runner does not have.
        case $e in python3 | python) command -v "$e.exe" >/dev/null 2>&1 || continue ;; esac
        cp "$testdir/wsl2-exe-shim.sh" "$shimdir/$e"
        chmod +x "$shimdir/$e"
    done
    export PATH="$shimdir:$PATH"
fi

command -v httrack >/dev/null || {
    echo "::error::no httrack.exe in $bin"
    exit 1
}

# Out of the environment before the first child forks below: an inherited token
# could post a commit status in the name of the run.
ci_watchdog_token=${WATCHDOG_TOKEN:-}
unset WATCHDOG_TOKEN

# httrack.exe is native, so MSYS rewrites any argument shaped like a
# POSIX path, and a URL path is shaped exactly like one: "/a/b.html"
# reached the engine as "C:/Program Files/Git/a/b.html". Switch that
# off, and hand the tests a TMPDIR that is already a Windows path.
if test "$HTTRACK_SUITE_BACKEND" = wsl2; then
    # A Linux shell does not fold the CRLF that Windows text-mode stdout
    # produces, the way MSYS does, so ask the engine for the bytes it wrote.
    # WSLENV is what carries it outward to a Windows process; the workflow's own
    # WSLENV runs the other way and cannot help here.
    export HTS_BINARY_STDIO=1
    export WSLENV="${WSLENV:+$WSLENV:}HTS_BINARY_STDIO"
    # The Linux view, not the native one: a WSL2 shell cannot mktemp into a
    # drive-letter path. Tests hand the engine drvfs paths and the shim above
    # translates them, which is why RUNNER_TEMP has to stay on a Windows volume.
    TMPDIR="$(drvfs_path -u "$RUNNER_TEMP")"
else
    export MSYS_NO_PATHCONV=1
    export MSYS2_ARG_CONV_EXCL='*'
    TMPDIR="$(cygpath -m "$RUNNER_TEMP")"
fi
export TMPDIR

# Mirror what configure hands the suite. LC_ALL sets the codeset MSYS maps
# a UTF-8 mirror name onto UTF-16 with, which the intl crawls "test -f".
export HTTPS_SUPPORT=yes BROTLI_ENABLED=yes ZSTD_ENABLED=yes
export LC_ALL=C.UTF-8

# 600s clears the 540s a three-pass crawl may take under local-crawl.sh.
per_test=600

# The suite must give up before the 50-minute step timeout, which keeps no log.
# It stays at the serial budget, because a tighter one fails jobs=1 (23 min).
suite_deadline=1800
started=$SECONDS

# Reaches the artifact whenever the step ends on its own terms, which the
# tail of its log may not. Absolute, since a .test may have chdir'd.
progress=suite-progress.log
: >"$progress"
export HTTRACK_PROGRESS_LOG="$PWD/$progress"

# Any live worker moves the log, so this catches only a stalled suite.
stuck=900
# The native watchdog covers the first 750s, where every #795 death lands.
watchdog='' ci_watchdog_pid=''
# Progress lines re-arm $stuck, so this caps the wall clock. 2520s clears the
# 1800+600 worst case and leaves 480s of the step to fail and upload (#1126).
hard_deadline=2520
ci_start_native_watchdog "$PWD/$progress" && watchdog=$ci_watchdog_pid
test -n "$watchdog" || echo "no off-box watchdog: no usable PowerShell"
ci_suite_heartbeat 960 360 "$progress" "$stuck" $$ "$hard_deadline" &
heartbeat=$!
trap 'set +e; kill "$heartbeat" 2>/dev/null; ci_reap_recorded_watchdog "$PWD"' EXIT

pass=0 fail=0 skip=0 lost=0 failed="" skipped="" vanished="" deadline=0
# Tests in flight at once, min(2*nproc, 16), unless the caller pins it
# (windows-build.yml does): each binds its own ephemeral-port server, and they
# mostly sleep.
cores=$(nproc 2>/dev/null || echo "${NUMBER_OF_PROCESSORS:-2}")
case "$cores" in '' | 0 | *[!0-9]*) cores=2 ;; esac
jobs=$((cores * 2))
test "$jobs" -le 16 || jobs=16
# So a test can pin the width; a nonsense value is named rather than obeyed.
case "${HTTRACK_SUITE_JOBS:-}" in
'') ;;
0 | *[!0-9]*) echo "::warning::ignoring HTTRACK_SUITE_JOBS=$HTTRACK_SUITE_JOBS" ;;
*) jobs=$HTTRACK_SUITE_JOBS ;;
esac
# wait -n is bash 4.3, and macOS drives this script under 3.2
# (172_ci-windows-driver.test): with no way to wait for a free slot, run serially.
pool=
! bash_at_least 4 3 || pool=1
test -n "$pool" || jobs=1
# kill_tree's last-resort sweep (testlib.sh) kills every engine and every python
# on the host, so it is sound only while one test is in flight.
if test "$jobs" -gt 1; then
    unset HTTRACK_EXCLUSIVE_HOST
else
    export HTTRACK_EXCLUSIVE_HOST=1
fi

# A worker cannot increment a counter of ours, so every outcome is written here
# and the tally read back once the pool has drained.
results=suite-results
rm -rf "$results"
mkdir -p "$results"

# Seconds a rerun of one test may take: what is left of the suite deadline, capped
# at one test's budget, and 0 once that deadline has passed (#1126).
ci_rerun_budget() {
    local left=$((suite_deadline - (SECONDS - started)))
    test "$left" -le "$per_test" || left=$per_test
    test "$left" -ge 0 || left=0
    echo "$left"
}

# Run test $1 to completion, within $2 seconds or $per_test: its verdict on stdout,
# a failure's 25-line tail into $results/$1.tail, and its status last into
# $results/$1.rc, which says it got there.
run_one_test() (
    local t=$1 budget=${2:-$per_test} rc=0 left ttmp
    # Its own TMPDIR, since dump_crawl_logs (testlib.sh) globs the whole of it.
    # Windows-shaped like the export above: the tests hand it to a native exe.
    ttmp="$TMPDIR/suite.$t"
    rm -rf "$ttmp" 2>/dev/null || true
    mkdir -p "$ttmp"
    # Same guard "make check" uses on POSIX, so a wedge is diagnosed the
    # same way on every platform. It dumps before it kills, which a bare
    # run_with_timeout cannot: by the time that returns, the tree whose
    # stack we wanted is already gone.
    HTTRACK_TEST_TIMEOUT=$budget TMPDIR="$ttmp" \
        bash ./test-timeout.sh "$t" >"$t.log" 2>&1 || rc=$?
    case "$rc" in
    0) echo "PASS $t" ;;
    77) echo "SKIP $t" ;;
    124)
        # test-timeout.sh has already written the process list, the stacks
        # and the killed crawl's own logs into $t.log.
        echo "FAIL $t (timed out, tree killed)"
        tail -n 25 "$t.log" | sed 's/^/      /' >"$results/$t.tail"
        ;;
    *)
        echo "FAIL $t (exit $rc)"
        # Captured before the trace appends below, or an intermittent failure
        # reports the tail of the re-run that passed.
        tail -n 25 "$t.log" | sed 's/^/      /' >"$results/$t.tail"
        # These assert with `test "$(...)" == "..." || exit 1`, which
        # says nothing at all on failure. Re-run traced, still bounded.
        left=$(ci_rerun_budget)
        if [ "$left" -gt 0 ]; then
            # Noted first, or a slow trace reads as a wedge to the watchdog,
            # which would then kill the step in the middle of writing it.
            echo "RERUN $t" >>"$progress"
            # Handed the same TMPDIR: the trace runs outside test-timeout.sh,
            # which is what gave the first run one of its own.
            TMPDIR="$ttmp" run_with_timeout "$left" bash -x "$t" >>"$t.log" 2>&1 || true
            echo "      --- traced re-run ---" >>"$results/$t.tail"
            tail -n 25 "$t.log" | sed 's/^/      /' >>"$results/$t.tail"
        else
            echo "no trace: past the ${suite_deadline}s suite deadline" |
                tee -a "$t.log" | sed 's/^/      /' >>"$results/$t.tail"
        fi
        ;;
    esac
    echo "$rc $t" >>"$progress"
    # Never fatal: Windows may still hold a file the killed tree left open.
    rm -rf "$ttmp" 2>/dev/null || true
    echo "$rc" >"$results/$t.rc"
)

# Workers still running, into $workers. Counted, not taken from wait -n, which
# returns for any job (the heartbeat included) and cannot be told which to watch.
workers=0
count_workers() {
    local p
    workers=0
    for p in ${pids[@]+"${pids[@]}"}; do
        if kill -0 "$p" 2>/dev/null; then workers=$((workers + 1)); fi
    done
}

# label:pattern, globbed rather than enumerated so a new NNN_engine-*.test or
# NNN_local-*.test is picked up instead of silently getting zero coverage. Every
# entry carries a metacharacter, or nullglob cannot empty it and the gate in
# ci_expand_categories has nothing to catch.
# testlib and crawllib cover what most tests here rest on.
categories=(runnable:'00_runnable*.test' engine:'*_engine-*.test' zlib:'*_zlib-*.test'
    local:'*_local-*.test' watchdog:'*_watchdog*.test'
    testlib:'*_testlib-*.test' crawllib:'*_crawllib*.test'
    crawl-harness:'*_crawl-harness-*.test'
    proxy-https:'*_crawl_proxy_https.test' log-salvage:'*_crawl-log-salvage.test')
ci_expand_categories "${categories[@]}" || exit 1
ci_slowest_first
tests=(${ci_tests[@]+"${ci_tests[@]}"})
# notice, not warning: reap_leftover_processes spends the warning budget, and
# this fires once, before the heartbeat starts spending the notice one.
test -z "$ci_repeats" ||
    ci_annotate notice "a test matched two categories" \
        "scheduled once each: ${ci_repeats}"

pids=() ran_tests=()
for t in "${tests[@]}"; do
    elapsed=$((SECONDS - started))
    if [ "$elapsed" -ge "$suite_deadline" ]; then
        echo "::error::suite deadline: ${elapsed}s elapsed, stopping before $t"
        echo "DEADLINE before $t after ${elapsed}s" >>"$progress"
        # Per-test start times, so the slow ones are named rather than guessed.
        sed 's/^/      /' "$progress"
        deadline=1
        break
    fi
    echo "RUN $t at ${elapsed}s" >>"$progress"
    ran_tests+=("$t")
    if test "$jobs" -eq 1; then
        # Never fatal: a worker killed by a signal is one failed test, not the
        # end of the suite, and only the gates below may stop it (errexit).
        run_one_test "$t" || true
        continue
    fi
    count_workers
    while test "$workers" -ge "$jobs"; do
        wait -n 2>/dev/null || true
        count_workers
    done
    run_one_test "$t" &
    pids+=("$!")
done
# Never a bare wait, which would also wait on the heartbeat and never return.
for p in ${pids[@]+"${pids[@]}"}; do
    wait "$p" 2>/dev/null || true
done
# An outage can fail several tests and leave WSL2's error line in only one of their
# logs (#1672), so a run that saw one re-runs every test that failed. That costs
# those tests, where repeating the leg costs twenty minutes.
retried="" caught="" fails=""
for t in ${ran_tests[@]+"${ran_tests[@]}"}; do
    ci_read_outcome "$t" "$results"
    test "$ci_outcome" = fail || continue
    fails="$fails $t"
    ci_test_lost_interop "$t" && caught="$caught $t"
done
if test -n "$caught"; then
    for t in $fails; do
        left=$(ci_rerun_budget)
        test "$left" -gt 0 || break
        # The first run's log kept under its own name, and uploaded with the
        # rest, because the retry writes a fresh one and a second failure must
        # be read on its own output.
        test ! -f "$t.log" || mv -f "$t.log" "$t.first.log"
        # Or the first failure's tail is printed under a green tally.
        rm -f "$results/$t.tail"
        echo "RETRY $t" >>"$progress"
        run_one_test "$t" "$left" | sed 's/^/retry: /'
        retried="$retried $t"
    done
fi

# In test order, once nothing is still writing: eight workers interleaving their
# failure tails is noise.
for t in ${ran_tests[@]+"${ran_tests[@]}"}; do
    ci_read_outcome "$t" "$results"
    case "$ci_outcome" in
    pass) pass=$((pass + 1)) ;;
    skip) skip=$((skip + 1)) skipped="$skipped $t" ;;
    fail) fail=$((fail + 1)) failed="$failed $t" ;;
    *)
        lost=$((lost + 1)) vanished="$vanished $t"
        # Its own verdict, not a FAIL: a test that crashed is not a worker killed
        # under it.
        ci_lost_reason "$t"
        echo "LOST $t (worker left no status; $ci_reason)"
        ;;
    esac
    test ! -s "$results/$t.tail" || cat "$results/$t.tail"
done
# An orphaned httrack.exe spins and starves the runner ("lost communication"). Once,
# at the end: matching by image name, an earlier reap cannot spare a live sibling.
reap_leftover_processes "the suite" | tee -a "$progress"
echo "ran=$((pass + fail + skip + lost)) pass=$pass fail=$fail skip=$skip lost=$lost" |
    tee -a "$GITHUB_STEP_SUMMARY"
# A rescued leg is green, so the annotation is what tells a reader an outage
# happened at all, and which failures were excused by it.
test -z "$retried" || {
    echo "interop-retried:$retried" | tee -a "$GITHUB_STEP_SUMMARY"
    ci_annotate warning "WSL2 lost its interop channel" \
        "$(printf 'caught by:%s\nretried once:%s\n' "$caught" "$retried")"
}

# Every gate here exits 77, so an all-skipped suite would report green having
# tested nothing: pin the skips, and floor the passes in case the glob empties.
# The pinned lists (per-entry reasons above ci_expected_skips_for_backend) are
# compared as a sorted set below, so glob discovery order can't cause a false
# mismatch, and picked by backend, since a skip tied to the MSYS shell need not
# hold under wsl2, which drives the same .exe from a different shell.
ci_expected_skips_for_backend "$HTTRACK_SUITE_BACKEND" || exit 1
expected_skips=$ci_skip_list
# First, or the deadline reads as an unexplained shortfall in the gates below.
[ "$deadline" -eq 0 ] || {
    echo "::error::suite did not finish within ${suite_deadline}s"
    exit 1
}
# Ahead of the gates below, each of which a lost worker can trip on its own: it
# leaves the pass count short and the skip set holed.
test "$lost" -eq 0 ||
    echo "::error::worker(s) vanished with no status, re-run this leg:$vanished"
# Lowered only by the staged runs of tests 337 and 495, so they stage fewer stubs.
# Any other value keeps 90, so a stray setting cannot pass a short run.
min_pass=${HTTRACK_SUITE_MIN_PASS:-90}
case "$min_pass" in 0 | *[!0-9]*) min_pass=90 ;; esac
[ "$pass" -ge "$min_pass" ] || {
    echo "::error::only $pass tests passed ($skip skipped)"
    # Vanished workers lower the count without anything having failed.
    [ "$lost" -gt 0 ] || exit 1
}
# Word-split on whitespace (space-joined $skipped, newline-joined
# expected_skips both work) and sort, so the compare is a set, not a string.
# shellcheck disable=SC2086 # the splitting is what makes it a set
got=$(printf '%s\n' $skipped | sort)
# shellcheck disable=SC2086
want=$(printf '%s\n' $expected_skips | sort)
if [ "$got" != "$want" ]; then
    echo "::error::skip set changed from expected; - missing, + newly skipped"
    diff -u <(echo "$want") <(echo "$got") | tail -n +3 | sed 's/^/      /' || true
    # A worker that vanished cannot have recorded its skip, so the set differs
    # for a reason we already know; keep that a re-run, not a red.
    [ "$lost" -gt 0 ] || exit 1
fi
[ "$fail" -eq 0 ] || {
    # 3 where WSL2's interop dropped under every failure, 1 for a real red.
    # shellcheck disable=SC2086 # the splitting is what names the tests
    ci_failure_verdict $failed || exit $?
}
# Last, and 3 rather than 1: nothing failed on its own terms, so this leg is one to
# repeat rather than a red to investigate (#1228).
[ "$lost" -eq 0 ] || exit 3
