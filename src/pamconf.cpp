#include "pamconf.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common.h"

namespace {
const char NOTE[] = "# Added by linux-hello; undo with: linux-hello disable";
// The leading dash keeps PAM quiet if the module is ever missing.
const char RULE[] = "-auth       sufficient    pam_linux_hello.so";

bool exists(const std::string &p) { return access(p.c_str(), F_OK) == 0; }

bool slurp(const std::string &path, std::string &out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

std::string vendorFile(const std::string &service, const PamPaths &p) {
    for (auto &d : p.vendor)
        if (exists(d + "/" + service)) return d + "/" + service;
    return "";
}

// Replaces the file atomically, keeping owner and mode, so that an
// interruption can never leave a half-written PAM file behind.
bool replaceFile(const std::string &path, const std::string &data, std::string &error) {
    struct stat st{};
    mode_t mode = 0644;
    uid_t uid = 0;
    gid_t gid = 0;
    if (stat(path.c_str(), &st) == 0) mode = st.st_mode & 07777, uid = st.st_uid, gid = st.st_gid;
    std::string tmp = path + ".linux-hello-new";
    unlink(tmp.c_str());
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    bool ok = fd >= 0;
    if (ok) {
        ok = write(fd, data.data(), data.size()) == ssize_t(data.size());
        if (geteuid() == 0) ok = ok && fchown(fd, uid, gid) == 0;
        ok = ok && fchmod(fd, mode) == 0 && fsync(fd) == 0;
        ok = close(fd) == 0 && ok;
        ok = ok && rename(tmp.c_str(), path.c_str()) == 0;
    }
    if (!ok) {
        error = path + ": " + strerror(errno);
        unlink(tmp.c_str());
    }
    return ok;
}

std::string realOf(const std::string &path) {
    char buf[PATH_MAX];
    return realpath(path.c_str(), buf) ? buf : path;
}
}  // namespace

std::string pamInsert(const std::string &content, bool &ok) {
    std::istringstream in(content);
    std::vector<std::string> lines;
    for (std::string l; std::getline(in, l);) lines.push_back(l);
    // Go right before the shared password stack, after guards such as
    // pam_nologin or pam_succeed_if; failing that, before the first auth rule.
    long stack = -1, first = -1;
    for (size_t i = 0; i < lines.size(); i++) {
        auto w = split(lines[i]);
        if (w.empty() || w[0][0] == '#') continue;
        bool auth = w[0] == "auth" || w[0] == "-auth";
        if (auth && first < 0) first = long(i);
        bool include = w[0] == "@include" && w.size() > 1 && w[1].find("auth") != std::string::npos;
        include = include || (auth && w.size() > 2 && (w[1] == "include" || w[1] == "substack"));
        if (auth && lines[i].find("pam_unix.so") != std::string::npos) include = true;
        if (include && stack < 0) stack = long(i);
    }
    long at = stack >= 0 ? stack : first;
    ok = at >= 0;
    if (!ok) return content;
    lines.insert(lines.begin() + at, {NOTE, RULE});
    std::string out;
    for (auto &l : lines) out += l + "\n";
    return out;
}

std::string pamStrip(const std::string &content) {
    std::istringstream in(content);
    std::string out;
    for (std::string l; std::getline(in, l);) {
        bool comment = !trim(l).empty() && trim(l)[0] == '#';
        if (l == NOTE || (!comment && l.find("pam_linux_hello.so") != std::string::npos)) continue;
        out += l + "\n";
    }
    return out;
}

std::vector<std::string> pamServices(const std::string &target, const PamPaths &p, std::string &error) {
    static const std::vector<std::string>
        sudo = {"sudo", "sudo-i"}, polkit = {"polkit-1"},
        // Plasma runs kde-fingerprint next to the password prompt, so the
        // user can type while the camera is looking.
        lock = {"kde-fingerprint", "gdm-password", "cinnamon-screensaver", "mate-screensaver", "xfce4-screensaver",
                "xscreensaver", "light-locker", "swaylock", "hyprlock", "gtklock", "waylock", "i3lock", "xlock",
                "cosmic-greeter"},
        login = {"login", "gdm-password", "sddm", "plasmalogin", "lightdm", "lxdm", "greetd", "ly", "cosmic-greeter"},
        never = {"sshd", "remote", "other", "cockpit", "vsftpd", "samba", "su-l", "runuser", "runuser-l", "passwd",
                 "chpasswd", "system-auth", "password-auth", "system-login", "system-local-login", "common-auth",
                 "common-password", "common-account", "common-session", "fingerprint-auth", "smartcard-auth"};
    std::vector<std::string> want, out;
    auto add = [&](const std::vector<std::string> &v) { want.insert(want.end(), v.begin(), v.end()); };
    if (target == "sudo") add(sudo);
    else if (target == "polkit") add(polkit);
    else if (target == "lock") add(lock);
    else if (target == "login") add(login);
    else if (target == "all") add(sudo), add(polkit), add(lock), add(login);
    else {
        if (target.empty() || target[0] == '.' || target.find('/') != std::string::npos ||
            std::find(never.begin(), never.end(), target) != never.end()) {
            error = target + ": " + tr("this service cannot use face login", "este servicio no puede usar la cara");
            return {};
        }
        if (!exists(p.etc + "/" + target) && vendorFile(target, p).empty()) {
            error = target + ": " + tr("no such PAM service", "no existe ese servicio PAM");
            return {};
        }
        return {target};
    }
    // Older Plasma packages have no separate fingerprint service.
    bool fp = exists(p.etc + "/kde-fingerprint") || !vendorFile("kde-fingerprint", p).empty();
    if (!fp && (target == "lock" || target == "all")) want.push_back("kde");
    for (auto &s : want)
        if ((exists(p.etc + "/" + s) || !vendorFile(s, p).empty()) && std::find(out.begin(), out.end(), s) == out.end())
            out.push_back(s);
    return out;
}

bool pamEnabled(const std::string &service, const PamPaths &p) {
    std::string c;
    return slurp(p.etc + "/" + service, c) && pamStrip(c) != c && c.find(RULE) != std::string::npos;
}

bool pamEnable(const std::string &service, const PamPaths &p, std::string &error) {
    if (pamEnabled(service, p)) return true;
    std::string path = p.etc + "/" + service, content;
    if (exists(path)) {
        path = realOf(path);
        if (path.compare(0, realOf(p.etc).size() + 1, realOf(p.etc) + "/") != 0) {
            error = path + ": " + tr("is a link outside the PAM directory", "es un enlace fuera del directorio de PAM");
            return false;
        }
    }
    if (!slurp(exists(path) ? path : vendorFile(service, p), content)) {
        error = service + ": " + strerror(errno);
        return false;
    }
    bool ok = false;
    std::string changed = pamInsert(pamStrip(content), ok);
    if (!ok) {
        error = service + ": " + tr("no auth rules found", "no tiene reglas auth");
        return false;
    }
    return replaceFile(path, changed, error);
}

bool pamDisable(const std::string &service, const PamPaths &p, std::string &error) {
    std::string path = p.etc + "/" + service, content;
    if (!slurp(path, content)) return true;
    std::string clean = pamStrip(content);
    if (clean == content || content.find("pam_linux_hello.so") == std::string::npos) return true;
    path = realOf(path);
    // Drop our copy of a vendor file so that distribution updates apply again.
    std::string vendor;
    if (slurp(vendorFile(service, p), vendor) && pamStrip(vendor) == clean) {
        if (unlink(path.c_str()) == 0) return true;
        error = path + ": " + strerror(errno);
        return false;
    }
    return replaceFile(path, clean, error);
}

std::vector<std::string> pamEnabledServices(const PamPaths &p) {
    std::vector<std::string> out;
    if (DIR *d = opendir(p.etc.c_str())) {
        while (dirent *e = readdir(d))
            if (e->d_name[0] != '.' && pamEnabled(e->d_name, p)) out.push_back(e->d_name);
        closedir(d);
    }
    std::sort(out.begin(), out.end());
    return out;
}
