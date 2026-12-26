#!/usr/bin/env bash
# Builds every package into dist/. Run it in the container from
# packaging/Containerfile.build, or use scripts/build-release.sh.
# LH_BUILD_DIR selects an existing build (used by the packaging tests).
set -euo pipefail
cd "$(dirname "$0")/.."
version=$(sed -n 's/^project(linux-hello VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
arch=$(uname -m)
case $arch in x86_64) deb=amd64 ;; aarch64) deb=arm64 ;; *) echo "unsupported: $arch" >&2; exit 1 ;; esac
build=${LH_BUILD_DIR:-build/release}
dist=${LH_DIST_DIR:-dist}
[[ -n ${LH_BUILD_DIR:-} ]] || scripts/compile.sh "$build"
mkdir -p "$dist"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
umask 022

DESTDIR=$work/base cmake --install "$build" --strip >/dev/null
b=$work/base
install -Dm755 packaging/setup.sh "$b/usr/share/linux-hello/setup.sh"
tar -xzf third_party/opencv.tar.gz -C "$work" --strip-components=1 --wildcards '*/LICENSE' '*/COPYRIGHT'
lic=$b/usr/share/licenses/linux-hello
install -Dm644 LICENSE "$lic/LICENSE"
install -Dm644 "$work/LICENSE" "$lic/LICENSE.opencv"
install -Dm644 packaging/THIRD-PARTY.md "$lic/THIRD-PARTY.md"
desktop-file-validate "$b"/usr/share/applications/*.desktop

variant() { # name, pam directory
    cp -a "$b" "$work/$1"
    if [[ $2 != /usr/lib64/security ]]; then
        mkdir -p "$work/$1$2"
        mv "$work/$1/usr/lib64/security/pam_linux_hello.so" "$work/$1$2/"
        rm -r "$work/$1/usr/lib64"
    fi
}

echo "== rpm"
rpmbuild -bb --quiet --define "_topdir $work/rpm" --define "lh_version $version" \
    --define "lh_stage $b" packaging/rpm/linux-hello.spec
find "$work/rpm/RPMS" -name '*.rpm' -exec cp {} "$dist/" \;

echo "== deb"
gui=(usr/bin/linux-hello-gui usr/share/applications usr/share/icons usr/share/polkit-1)
variant deb "/usr/lib/$arch-linux-gnu/security"
mkdir -p "$work/debgui"
for p in "${gui[@]}"; do
    mkdir -p "$work/debgui/$(dirname "$p")"; mv "$work/deb/$p" "$work/debgui/$p"
done
make_deb() { # tree, package, architecture, extra control fields
    install -d "$work/$1/DEBIAN"
    { echo "Package: $2"; echo "Version: $version"; echo "Architecture: $3"
      echo "Maintainer: arcsurf <25914566+arcsurf@users.noreply.github.com>"
      echo "Section: admin"; echo "Priority: optional"
      echo "Homepage: https://github.com/arcsurf/linux-hello"
      echo "Installed-Size: $(du -sk --exclude=DEBIAN "$work/$1" | cut -f1)"
      cat; } >"$work/$1/DEBIAN/control"
    dpkg-deb --root-owner-group -Zxz --build "$work/$1" "$dist/$2_${version}_$3.deb" >/dev/null
}
install -d "$work/deb/DEBIAN" "$work/deb/usr/share/doc/linux-hello"
cp LICENSE "$work/deb/usr/share/doc/linux-hello/copyright"
install -m755 packaging/deb/{postinst,prerm,postrm} "$work/deb/DEBIAN/"
echo /etc/linux-hello/config.ini >"$work/deb/DEBIAN/conffiles"
make_deb deb linux-hello "$deb" <<END
Depends: libc6 (>= 2.35), libpam0g, systemd
Description: sign in with your face using a Windows Hello infrared camera
 Face recognition for sudo, administrator prompts, the lock screen and login.
 It drives the infrared emitter of Windows Hello cameras through the standard
 Microsoft UVC control and keeps all data on this computer.
END
make_deb debgui linux-hello-gui all <<END
Depends: linux-hello (>= $version), python3-gi, gir1.2-gtk-4.0, pkexec | policykit-1
Description: graphical settings for linux-hello
 Window to add faces, try them and choose where face sign-in is used.
END

echo "== portable archive (Arch Linux)"
variant "linux-hello-$version-$arch" /usr/lib/security
tar -czf "$dist/linux-hello-$version-$arch.tar.gz" --owner=0 --group=0 -C "$work" "linux-hello-$version-$arch"
ls -l "$dist"
