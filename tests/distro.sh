#!/usr/bin/env bash
# Runs inside a distribution container, as root, with the repository mounted
# read-only at /src and test faces at /faces (see tests/run-distros.sh).
# Installs the real packages, then uses real sudo with a fake camera.
set -uo pipefail
fail() { echo "FAIL $*"; exit 1; }
quiet() { "$@" >/tmp/log 2>&1 || { tail -25 /tmp/log; fail "$*"; }; }
. /etc/os-release
case $ID in
arch) quiet pacman -Syu --noconfirm --needed base-devel sudo ;;
debian | ubuntu) quiet apt-get update; quiet apt-get install -y sudo systemd ;;
opensuse*) quiet zypper -n install sudo ;;
*) quiet dnf install -y sudo util-linux ;;
esac
useradd -m tester; useradd -m builder
# openSUSE asks for the target user's password by default.
printf 'Defaults !lecture\nDefaults !targetpw\nDefaults:tester timestamp_timeout=0\ntester ALL=(ALL) ALL\nbuilder ALL=(ALL) NOPASSWD: ALL\n' >/etc/sudoers.d/t
chmod 440 /etc/sudoers.d/t
# openSUSE ships its PAM files in /usr/lib/pam.d
[[ -f /etc/pam.d/sudo ]] && cp /etc/pam.d/sudo /tmp/sudo.before

quiet runuser -u builder -- bash /src/install.sh
grep -q "sudo linux-hello enroll" /tmp/log || fail "installer output"
linux-hello --version || fail "version"
! ldd /usr/libexec/linux-hellod | grep "not found" || fail "missing libraries"
command -v python3 >/dev/null && python3 -c '
import gi; gi.require_version("Gtk", "4.0"); from gi.repository import Gtk; print("GTK", Gtk.get_major_version(), Gtk.get_minor_version())' || fail "GUI dependencies"
systemd-analyze verify /usr/lib/systemd/system/linux-hello.service 2>&1 | grep -i "linux-hello.*\(unknown\|failed to parse\)" && fail "unit file"

mkdir -p /tmp/a /tmp/b
i=100; for f in /faces/a/*.jpg; do cp "$f" /tmp/a/${i}a.jpg; cp /faces/dark.jpg /tmp/a/${i}b.jpg; i=$((i + 1)); done
i=100; for f in /faces/b/*.jpg; do cp "$f" /tmp/b/${i}a.jpg; cp /faces/dark.jpg /tmp/b/${i}b.jpg; i=$((i + 1)); done
daemon() {
    [[ -n ${pid:-} ]] && { kill "$pid"; wait "$pid" 2>/dev/null; }
    LH_TEST_FRAMES=$1 /src/build/test/linux-hellod 2>>/tmp/daemon.log & pid=$!
    for _ in {1..50}; do linux-hello devices >/dev/null 2>&1 && return; sleep 0.1; done
    cat /tmp/daemon.log; fail "daemon start"
}
as_tester() { runuser -u tester -- sh -c "sudo -S id -u </dev/null 2>/tmp/sudo.err"; }
daemon /tmp/a
quiet linux-hello --user tester enroll
quiet linux-hello enable sudo
[[ $(as_tester) == 0 ]] || { cat /tmp/sudo.err /etc/pam.d/sudo; fail "sudo with the right face"; }
[[ -z $(SSH_CONNECTION=x as_tester) ]] || fail "sudo over SSH must not use the face"
runuser -u tester -- linux-hello --user builder list >/dev/null 2>&1 && fail "listing another user's faces"
runuser -u tester -- linux-hello remove all >/dev/null 2>&1 && fail "unprivileged removal"
daemon /tmp/b
[[ -z $(as_tester) ]] || fail "sudo with the wrong face"
kill "$pid"; wait "$pid" 2>/dev/null; pid=
[[ -z $(as_tester) ]] || fail "sudo without the service"

quiet runuser -u builder -- bash /src/install.sh --uninstall
[[ ! -e /usr/bin/linux-hello && ! -e /var/lib/linux-hello ]] || fail "leftovers"
grep -rl pam_linux_hello /etc/pam.d && fail "PAM still changed"
if [[ -f /tmp/sudo.before ]]; then [[ $(</tmp/sudo.before) == "$(</etc/pam.d/sudo)" ]] || fail "sudo PAM file differs"
else [[ ! -e /etc/pam.d/sudo ]] || fail "copied PAM file left behind"; fi
echo "PASS $PRETTY_NAME"
