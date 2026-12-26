#include "common.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

void logLine(const char *level, const std::string &msg) {
    fprintf(stderr, "%s: %s\n", level, msg.c_str());
}

std::string trim(const std::string &s) {
    auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    return s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
}

std::vector<std::string> split(const std::string &s) {
    std::istringstream in(s);
    std::vector<std::string> out;
    for (std::string w; in >> w;) out.push_back(w);
    return out;
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64(const uint8_t *d, size_t len) {
    std::string out;
    out.reserve((len + 2) / 3 * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = d[i] << 16 | (i + 1 < len ? d[i + 1] << 8 : 0) | (i + 2 < len ? d[i + 2] : 0);
        out += B64[v >> 18 & 63];
        out += B64[v >> 12 & 63];
        out += i + 1 < len ? B64[v >> 6 & 63] : '=';
        out += i + 2 < len ? B64[v & 63] : '=';
    }
    return out;
}

bool unbase64(const std::string &in, std::vector<uint8_t> &out) {
    out.clear();
    uint32_t v = 0;
    int bits = 0;
    for (char c : in) {
        if (c == '=') break;
        const char *p = c ? strchr(B64, c) : nullptr;
        if (!p) return false;
        v = v << 6 | uint32_t(p - B64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(uint8_t(v >> bits));
        }
    }
    return true;
}

bool unhex(const std::string &in, std::vector<uint8_t> &out) {
    out.clear();
    if (in.empty() || in.size() % 2) return false;
    for (size_t i = 0; i < in.size(); i += 2) {
        if (!isxdigit((unsigned char)in[i]) || !isxdigit((unsigned char)in[i + 1])) return false;
        out.push_back(uint8_t(strtoul(in.substr(i, 2).c_str(), nullptr, 16)));
    }
    return true;
}

bool validUserName(const std::string &s) {
    if (s.empty() || s.size() > 256 || s[0] == '-') return false;
    return std::all_of(s.begin(), s.end(), [](unsigned char c) {
        return c > 32 && c != 127 && c != '/' && c != ':';
    });
}

std::string readSmallFile(const std::string &path) {
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return trim(ss.str());
}

bool isSpanish() {
    static const bool es = [] {
        for (const char *name : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
            const char *v = getenv(name);
            if (v && *v) return strncmp(v, "es", 2) == 0;
        }
        return false;
    }();
    return es;
}

Config Config::load(const std::string &path) {
    Config c;
    std::ifstream f(path);
    std::string line;
    for (int n = 1; std::getline(f, line); n++) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        auto eq = line.find('=');
        std::string key = trim(line.substr(0, eq));
        std::string val = eq == std::string::npos ? "" : trim(line.substr(eq + 1));
        auto flag = [&] { return val == "true" || val == "yes" || val == "1" || val == "on"; };
        auto num = [&](double lo, double hi, double def) {
            char *end = nullptr;
            double v = strtod(val.c_str(), &end);
            if (val.empty() || *end || !(v >= lo && v <= hi)) {
                logLine("warning", path + ":" + std::to_string(n) + ": invalid value, using default");
                return def;
            }
            return v;
        };
        if (key == "device") c.device = val.empty() ? "auto" : val;
        else if (key == "allow_rgb") c.allowRgb = flag();
        else if (key == "liveness") c.liveness = flag();
        else if (key == "threshold_ir") c.thresholdIr = num(0.3, 0.95, c.thresholdIr);
        else if (key == "threshold_rgb") c.thresholdRgb = num(0.3, 0.95, c.thresholdRgb);
        else if (key == "timeout") c.timeout = int(num(1, 30, c.timeout));
        else if (key == "min_matches") c.minMatches = int(num(1, 20, c.minMatches));
        else if (key == "max_failures") c.maxFailures = int(num(1, 100, c.maxFailures));
        else if (key == "lockout_seconds") c.lockoutSeconds = int(num(0, 86400, c.lockoutSeconds));
        else if (key == "ir_control") c.irControl = val;
        else logLine("warning", path + ":" + std::to_string(n) + ": unknown option " + key);
    }
    return c;
}

LineSocket::~LineSocket() {
    if (fd_ >= 0) close(fd_);
}

bool LineSocket::send(const std::string &line) {
    std::string out = line + "\n";
    size_t off = 0;
    while (off < out.size()) {
        ssize_t n = ::send(fd_, out.data() + off, out.size() - off, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        off += size_t(n);
    }
    return true;
}

bool LineSocket::recv(std::string &line, int timeoutMs, size_t maxLen) {
    using clock = std::chrono::steady_clock;
    auto deadline = clock::now() + std::chrono::milliseconds(timeoutMs);
    for (;;) {
        auto nl = buf_.find('\n');
        if (nl != std::string::npos) {
            line = buf_.substr(0, nl);
            buf_.erase(0, nl + 1);
            return true;
        }
        if (buf_.size() > maxLen) return false;
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now()).count();
        if (left <= 0) return false;
        pollfd p{fd_, POLLIN, 0};
        int r = poll(&p, 1, int(left));
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return false;
        char tmp[8192];
        ssize_t n = ::recv(fd_, tmp, sizeof tmp, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        buf_.append(tmp, size_t(n));
    }
}

bool LineSocket::peerClosed() const {
    pollfd p{fd_, POLLRDHUP, 0};
    return poll(&p, 1, 0) > 0 && (p.revents & (POLLRDHUP | POLLHUP | POLLERR));
}

int LineSocket::connectTo(const std::string &path) {
    sockaddr_un sa{};
    sa.sun_family = AF_UNIX;
    if (path.size() >= sizeof sa.sun_path) return -1;
    memcpy(sa.sun_path, path.c_str(), path.size() + 1);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    if (connect(fd, reinterpret_cast<sockaddr *>(&sa), sizeof sa) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}
