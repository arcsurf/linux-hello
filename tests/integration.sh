#!/usr/bin/env bash
# End-to-end test of the daemon and CLI with a fake camera.
# Usage: tests/integration.sh <LH_TESTING build dir> <person A images dir> <person B images dir>
# Lit frames are interleaved with dark ones, as a strobing camera produces.
set -uo pipefail
build=$1 a=$2 b=$3
t=$(mktemp -d); pid=
trap '[[ -n $pid ]] && kill $pid 2>/dev/null; rm -rf "$t"' EXIT
export LH_TEST_STATE=$t/state LH_TEST_SOCKET=$t/s LH_TEST_CONFIG=$t/config.ini
export LH_TEST_MODELS=$PWD/third_party LC_ALL=C
fails=0
check() { # description expected-exit command...
    local what=$1 want=$2; shift 2
    "$@" >"$t/out" 2>&1; local got=$?
    if [[ $got == "$want" ]]; then echo "ok   $what"
    else echo "FAIL $what (exit $got)"; sed 's/^/     /' "$t/out"; fails=$((fails + 1)); fi
}
frames() { # source-dir mode
    local n=0 f; rm -rf "$t/f"; mkdir "$t/f"
    for f in "$1"/*.jpg; do
        # Without strobing the light is constant, so repeat a single picture.
        [[ $2 == steady && $n -gt 0 ]] && break
        cp "$f" "$t/f/$(printf %03d $n)a.jpg"
        [[ $2 == strobe ]] && cp "$t/dark.jpg" "$t/f/$(printf %03d $n)b.jpg"
        n=$((n + 1))
    done
}
start() {
    [[ -n $pid ]] && { kill $pid; wait $pid 2>/dev/null; }
    LH_TEST_FRAMES=$t/f "$build/linux-hellod" 2>>"$t/log" & pid=$!
    for _ in {1..50}; do [[ -S $t/s ]] && "$cli" devices >/dev/null 2>&1 && return; sleep 0.1; done
}
cli=$build/linux-hello
printf 'timeout=3\nmax_failures=2\nlockout_seconds=30\n' >"$t/config.ini"
base64 -d >"$t/dark.jpg" <"$(dirname "$0")/dark.jpg.b64"

frames "$a" strobe; start
check "devices" 0 "$cli" devices
check "verify before enrolling" 1 "$cli" verify
check "enrol person A" 0 "$cli" enroll --label "test face"
check "list shows the face" 0 bash -c "'$cli' list | grep -q 'test face'"
check "person A is accepted" 0 "$cli" verify
check "test shows scores" 0 bash -c "'$cli' --raw test | grep -q SCORE"
frames "$a" steady; start
check "person A without emitter light is rejected" 1 "$cli" verify
frames "$b" strobe; start
check "person B is rejected" 1 "$cli" verify
check "person B is rejected again" 1 "$cli" verify
check "then face login is locked out" 0 bash -c "'$cli' --raw verify | grep -q locked-out"
check "unknown user" 1 "$cli" --user no-such-user verify
check "remove unknown face" 1 "$cli" remove 9
check "remove face" 0 "$cli" remove 1
check "nothing left" 0 bash -c "'$cli' --raw list | grep -vq FACE"
[[ $(stat -c %a "$t/state") == 700 ]] || { echo "FAIL state directory mode"; fails=$((fails + 1)); }
[[ $fails == 0 ]] && echo "integration tests passed" || { cat "$t/log"; exit 1; }
