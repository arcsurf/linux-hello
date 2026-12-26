# linux-hello

Sign in to Linux with your face, using the same infrared cameras as Windows Hello.
[Versión en español](README.es.md)

It works for `sudo`, administrator prompts (polkit), the lock screen and login. The password always
keeps working, and everything stays on your computer: no accounts, no network.

## Install

```sh
git clone https://github.com/arcsurf/linux-hello && cd linux-hello
./install.sh
```

The installer detects the distribution and installs the native package from the latest release (or from
`dist/`, if you built it yourself).

| Distribution | Package |
|---|---|
| Fedora 44, 45 | RPM |
| RHEL, AlmaLinux, Rocky, CentOS Stream 9 and 10 | RPM (the same one) |
| Debian 12, 13 | DEB |
| Ubuntu 22.04, 24.04, 26.04, and derivatives such as Mint | DEB (the same one) |
| openSUSE Tumbleweed | RPM |
| Arch Linux and derivatives | pacman package |

RHEL and its derivatives are tested on AlmaLinux. On Fedora Atomic desktops the installer uses
`rpm-ostree`, which is not covered by the automated tests.

Then:

```sh
linux-hello devices        # is the infrared camera there?
sudo linux-hello enroll    # register your face
sudo linux-hello test      # live scores
sudo linux-hello enable    # sudo, administrator prompts and lock screen
sudo linux-hello enable login   # also the login screen
```

Or open **Linux Hello** from the application menu. If you wear glasses, enrol once with and once without.

`sudo linux-hello disable` undoes every change to the system configuration, and so does
`./install.sh --uninstall`, which also deletes the registered faces.

## Cameras

Windows Hello cameras keep their infrared emitter off until the computer asks for it, which is why many
appear black on Linux. Microsoft defines a standard USB control for this, and linux-hello uses it, so
there is no list of supported models:

| Camera | Support |
|---|---|
| USB cameras with Microsoft's face authentication or IR torch control | automatic; shown as "Windows Hello compatible" |
| USB infrared cameras whose emitter turns on by itself | automatic |
| USB infrared cameras that need a vendor-specific command | set `ir_control` in the configuration |
| Ordinary colour webcams | off by default, `allow_rgb = true`; **a photo can fool them** |
| MIPI cameras (many Surface models and some recent Intel laptops) | only if the kernel exposes them as a normal V4L2 capture device |

Formats: 8-bit grey, Y8I, Y10, Y12, Y16, YUYV, UYVY, NV12, MJPEG and RGB. The Lenovo 500 has been tested on real
hardware; reports about other models are welcome, with the output of `linux-hello devices`.

## Security

Please read this before relying on it.

- **It is a convenience, not a stronger password.** It has no security certification, unlike Windows Hello.
- With alternating illumination, the face must be lit by the camera's own emitter. This rejects phone and
  computer screens, which emit no infrared. It does **not** prove that the face is three-dimensional: a good
  infrared photograph, a mask or a malicious USB camera may get through.
- With the default threshold, measured on greyscale photos from the
  [LFW](http://vis-www.cs.umass.edu/lfw/) dataset, about 1 in 100,000 comparisons with a stranger matched and
  0.8% with the right person failed. Those are visible-light photos, so expect different figures with infrared,
  and worse ones for relatives and twins.
- With `sudo` or polkit enabled, a program running as you can ask for administrator rights while you sit in
  front of the camera, and your face will grant them. Leave them off if that worries you.
- It never runs for SSH sessions, and it pauses for a minute after five rejected attempts.
- Face data are numeric vectors, not pictures, in `/var/lib/linux-hello`. Only root can read them; they are
  not encrypted, so use disk encryption.
- Logging in with your face cannot unlock KWallet or GNOME Keyring, because they are encrypted with your password.

## How it works

`pam_linux_hello.so` asks `linux-hellod` over a Unix socket. That service is started on demand by systemd, runs
sandboxed, and is the only part that touches the camera and the face data. It finds the face with YuNet and
compares it with SFace, both through OpenCV on the CPU. The options are described in `/etc/linux-hello/config.ini`.

On openSUSE, `sudo` asks for root's password by default (`Defaults targetpw`), so face recognition for `sudo`
only applies after changing that setting or enrolling with `--user root`.

## Build

```sh
scripts/build-release.sh    # packages in dist/; needs podman or docker
```

Tests, after `scripts/fetch-deps.sh`:

```sh
podman run --rm --security-opt label=disable -v "$PWD:/src" linux-hello-build \
    /src/scripts/compile.sh build/test -DLH_TESTING=ON
build/test/unit
tests/fetch-faces.sh /tmp/faces                             # public dataset, 230 MB
tests/integration.sh build/test /tmp/faces/a /tmp/faces/b   # service and command line
tests/run-distros.sh /tmp/faces                             # packages on every distribution
```

## License

MIT. The packages include OpenCV and the models, see [THIRD-PARTY.md](packaging/THIRD-PARTY.md).
