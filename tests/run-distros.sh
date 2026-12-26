#!/usr/bin/env bash
# tests/run-distros.sh <faces dir> [image...]: tests dist/ on each distribution.
# Needs dist/ and build/test (scripts/compile.sh build/test -DLH_TESTING=ON).
set -uo pipefail
cd "$(dirname "$0")/.."
faces=$1; shift
(($#)) || set -- fedora:45 fedora:44 almalinux:9 almalinux:10 debian:12 debian:13 ubuntu:22.04 ubuntu:24.04 ubuntu:26.04 \
    opensuse/tumbleweed archlinux:latest
engine=$(command -v podman || command -v docker)
logs=$(mktemp -d)
for image; do
    case $image in localhost/*) ref=$image ;; fedora:*) ref=registry.fedoraproject.org/$image ;; opensuse/*) ref=docker.io/$image ;; *) ref=docker.io/library/$image ;; esac
    "$engine" run --rm --security-opt label=disable -v "$PWD:/src:ro" -v "$faces:/faces:ro" "$ref" \
        bash /src/tests/distro.sh >"$logs/${image//\//_}" 2>&1 &
done
wait
rc=0
for image; do
    log=$logs/${image//\//_}
    if grep -q ^PASS "$log"; then echo "ok   $image  $(grep ^GTK "$log")"
    else echo "FAIL $image"; tail -30 "$log"; rc=1; fi
done
rm -rf "$logs"
exit $rc
