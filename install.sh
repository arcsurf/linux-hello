#!/usr/bin/env bash
# linux-hello installer for Fedora, RHEL and derivatives, openSUSE, Debian,
# Ubuntu and derivatives, and Arch Linux.
#
#   ./install.sh                install (packages from ./dist if present,
#                               otherwise the latest GitHub release)
#   ./install.sh --from DIR     use the packages in DIR
#   ./install.sh --no-gui       leave out the graphical settings
#   ./install.sh --uninstall    remove everything, including the PAM changes
set -euo pipefail

repo=arcsurf/linux-hello
here=$(cd "$(dirname "${BASH_SOURCE[0]:-.}")" && pwd)
from= gui=1 uninstall=0
while (($#)); do
    case $1 in
    --from) from=${2:?--from needs a directory}; shift ;;
    --no-gui) gui=0 ;;
    --uninstall) uninstall=1 ;;
    -h | --help) sed -n '2,10s/^# \{0,1\}//p' "$0"; exit 0 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done

die() { echo "error: $*" >&2; exit 1; }
root() { if ((EUID == 0)); then "$@"; else sudo "$@"; fi; }

[[ -r /etc/os-release ]] || die "cannot identify this distribution"
. /etc/os-release
family=
for id in ${ID:-} ${ID_LIKE:-}; do
    case $id in
    fedora | rhel | centos | rocky | almalinux) family=rpm ;;
    *suse*) family=suse ;;
    debian | ubuntu) family=deb ;;
    arch | archlinux) family=arch ;;
    esac
    [[ -n $family ]] && break
done
[[ -n $family ]] || die "unsupported distribution: ${PRETTY_NAME:-unknown}"
[[ -d /usr/lib/systemd/system ]] || die "linux-hello needs systemd"
# Atomic desktops need the package layered instead.
if [[ $family == rpm && -e /run/ostree-booted ]]; then family=ostree; fi

if ((uninstall)); then
    case $family in
    rpm) root dnf remove -y linux-hello linux-hello-gui ;;
    ostree) root linux-hello disable all; root rpm-ostree uninstall linux-hello linux-hello-gui ;;
    suse) root zypper --non-interactive remove linux-hello linux-hello-gui ;;
    deb) root apt-get purge -y linux-hello linux-hello-gui ;;
    arch) root pacman -Rn --noconfirm linux-hello ;;
    esac
    exit
fi

arch=$(uname -m)
case $arch in x86_64) debarch=amd64 ;; aarch64) debarch=arm64 ;; *) die "unsupported architecture: $arch" ;; esac
case $family in
rpm | suse | ostree) patterns=("linux-hello-[0-9]*.$arch.rpm") guis=("linux-hello-gui-*.noarch.rpm") ;;
deb) patterns=("linux-hello_*_$debarch.deb") guis=("linux-hello-gui_*_all.deb") ;;
arch) patterns=("linux-hello-*-$arch.tar.gz") guis=() ;;
esac
((gui)) && patterns+=("${guis[@]}")

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
chmod 755 "$work" # apt and makepkg read it as another user
[[ -z $from && -d $here/dist ]] && from=$here/dist

if [[ -n $from ]]; then
    for p in "${patterns[@]}"; do
        # shellcheck disable=SC2086
        file=$(cd "$from" && ls -v $p 2>/dev/null | tail -1) || true
        [[ -n $file ]] || die "no package matching $p in $from"
        cp "$from/$file" "$work/"
    done
else
    command -v curl >/dev/null || die "curl is required"
    base=https://github.com/$repo/releases/latest/download
    curl -fsSL -o "$work/SHA256SUMS" "$base/SHA256SUMS" ||
        die "no release available; build the packages with scripts/build-release.sh"
    for p in "${patterns[@]}"; do
        name=
        while read -r _sum candidate; do
            # shellcheck disable=SC2053
            [[ $candidate == $p ]] && name=$candidate
        done <"$work/SHA256SUMS"
        [[ -n $name ]] || die "the release has no package for this system"
        echo "Downloading $name"
        curl -fSL --progress-bar -o "$work/$name" "$base/$name"
        (cd "$work" && grep -F "  $name" SHA256SUMS | sha256sum -c --quiet) || die "checksum mismatch: $name"
    done
    rm "$work/SHA256SUMS"
fi

echo "Installing linux-hello on ${PRETTY_NAME:-$family}"
case $family in
rpm) root dnf install -y "$work"/*.rpm ;;
ostree) root rpm-ostree install "$work"/*.rpm; echo "Reboot to finish the installation." ;;
suse) root zypper --non-interactive --no-gpg-checks install --allow-unsigned-rpm "$work"/*.rpm ;;
deb) root apt-get update -qq || true; root env DEBIAN_FRONTEND=noninteractive apt-get install -y "$work"/*.deb ;;
arch)
    ((EUID != 0)) || die "on Arch Linux run this as a normal user: makepkg refuses to run as root"
    if [[ -d $here/packaging/arch ]]; then cp "$here"/packaging/arch/* "$work/"
    else
        for f in PKGBUILD linux-hello.install; do
            curl -fsSL -o "$work/$f" "https://raw.githubusercontent.com/$repo/main/packaging/arch/$f"
        done
    fi
    extra=(); ((gui)) && extra=(python-gobject gtk4 polkit)
    ((gui)) && root pacman -S --needed --noconfirm "${extra[@]}"
    (cd "$work" && makepkg -si --noconfirm)
    ;;
esac

cat <<'END'

Next steps:
  linux-hello devices        check that your infrared camera is listed
  sudo linux-hello enroll    register your face
  sudo linux-hello test      see live recognition scores
  sudo linux-hello enable    use it for sudo, administrator prompts and the lock screen
END
