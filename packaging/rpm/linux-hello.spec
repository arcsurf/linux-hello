# Repackages the tree staged by scripts/package.sh.
%global debug_package %{nil}
%global __strip /bin/true
Name:           linux-hello
Version:        %{lh_version}
Release:        1
Summary:        Sign in with your face using a Windows Hello infrared camera
License:        MIT AND Apache-2.0
URL:            https://github.com/arcsurf/linux-hello
Requires:       pam
Requires:       systemd

%description
Face recognition for sudo, administrator prompts, the lock screen and login.
It drives the infrared emitter of Windows Hello cameras through the standard
Microsoft UVC control and keeps all data on this computer.

%package gui
Summary:        Graphical settings for linux-hello
BuildArch:      noarch
Requires:       %{name} >= %{version}
Requires:       polkit
Requires:       (python3-gobject or python313-gobject or python314-gobject)
Requires:       (gtk4 or typelib(Gtk) = 4.0)
Requires:       (gobject-introspection or typelib(cairo) = 1.0)
# openSUSE splits the introspection data from the library.
Requires:       (typelib(Gtk) = 4.0 if openSUSE-release)
Requires:       (typelib(cairo) = 1.0 if openSUSE-release)

%description gui
Window to add faces, try them and choose where face sign-in is used.

%install
cp -a %{lh_stage}/. %{buildroot}/

%post
if [ "$1" -eq 1 ]; then a=install; else a=upgrade; fi
/usr/share/linux-hello/setup.sh $a || :

%preun
if [ "$1" -eq 0 ]; then /usr/share/linux-hello/setup.sh remove || :; fi

%postun
if [ "$1" -eq 0 ]; then
    rm -rf /var/lib/linux-hello
    systemctl daemon-reload >/dev/null 2>&1 || :
fi

%files
%license /usr/share/licenses/linux-hello
/usr/bin/linux-hello
/usr/libexec/linux-hellod
/usr/lib64/security/pam_linux_hello.so
/usr/lib/systemd/system/linux-hello.*
/usr/share/linux-hello
%dir /etc/linux-hello
%config(noreplace) /etc/linux-hello/config.ini

%files gui
/usr/bin/linux-hello-gui
/usr/share/applications/io.github.arcsurf.LinuxHello.desktop
/usr/share/icons/hicolor/scalable/apps/io.github.arcsurf.LinuxHello.svg
/usr/share/polkit-1/actions/io.github.arcsurf.LinuxHello.policy
