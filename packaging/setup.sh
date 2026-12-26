#!/bin/sh
# Shared by every package's maintainer scripts: setup.sh install|upgrade|remove
set -u
have_systemd() { [ -d /run/systemd/system ]; }
have_selinux() { command -v semodule >/dev/null 2>&1 && command -v selinuxenabled >/dev/null 2>&1 && selinuxenabled; }

case "${1:-}" in
install|upgrade)
    if have_selinux; then
        semodule -i /usr/share/linux-hello/linux-hello.cil ||
            echo "linux-hello: the SELinux module could not be loaded" >&2
        restorecon -R /usr/libexec/linux-hellod /etc/linux-hello >/dev/null 2>&1
    fi
    if have_systemd; then
        systemctl daemon-reload
        systemctl try-restart linux-hello.service
    fi
    if [ "$1" = install ]; then
        systemctl enable linux-hello.socket >/dev/null 2>&1
        have_systemd && systemctl start linux-hello.socket
        echo "linux-hello: now run  sudo linux-hello enroll  and then  sudo linux-hello enable"
    fi
    ;;
remove)
    # PAM first: no service may keep a reference to the module.
    /usr/bin/linux-hello disable all
    systemctl disable linux-hello.socket >/dev/null 2>&1
    have_systemd && systemctl stop linux-hello.socket linux-hello.service
    have_selinux && semodule -r linux-hello
    ;;
*)
    echo "usage: $0 install|upgrade|remove" >&2
    exit 2
    ;;
esac
exit 0
