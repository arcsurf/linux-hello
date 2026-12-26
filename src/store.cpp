#include "store.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common.h"

// Format:
//   linux-hello 1 <user>
//   face <id> <created> <camera> <label...>
//   sample <base64 little-endian float32 vector>

std::vector<FaceTemplate> Store::load(unsigned uid, const std::string &user) const {
    std::vector<FaceTemplate> out;
    std::ifstream f(dir_ + "/" + std::to_string(uid));
    std::string line;
    // The name check stops a recycled uid from inheriting somebody else's face.
    if (!std::getline(f, line) || line != "linux-hello 1 " + user) return out;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        std::string kind;
        in >> kind;
        if (kind == "face") {
            FaceTemplate t;
            in >> t.id >> t.created >> t.camera;
            if (!in) return {};
            std::getline(in, t.label);
            t.label = trim(t.label);
            out.push_back(t);
        } else if (kind == "sample" && !out.empty()) {
            std::string b64;
            in >> b64;
            std::vector<uint8_t> raw;
            if (!unbase64(b64, raw) || raw.empty() || raw.size() % sizeof(float)) return {};
            Embedding e(raw.size() / sizeof(float));
            memcpy(e.data(), raw.data(), raw.size());
            for (float v : e)
                if (!std::isfinite(v)) return {};
            out.back().samples.push_back(e);
        }
    }
    return out;
}

bool Store::save(unsigned uid, const std::string &user, const std::vector<FaceTemplate> &faces) const {
    std::string path = dir_ + "/" + std::to_string(uid);
    if (faces.empty()) return unlink(path.c_str()) == 0 || errno == ENOENT;
    std::string data = "linux-hello 1 " + user + "\n";
    for (auto &t : faces) {
        data += "face " + std::to_string(t.id) + " " + std::to_string(t.created) + " " + t.camera + " " + t.label + "\n";
        for (auto &e : t.samples)
            data += "sample " + base64(reinterpret_cast<const uint8_t *>(e.data()), e.size() * sizeof(float)) + "\n";
    }
    mkdir(dir_.c_str(), 0700);
    std::string tmp = path + ".new";
    unlink(tmp.c_str());
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    bool ok = write(fd, data.data(), data.size()) == ssize_t(data.size()) && fsync(fd) == 0;
    ok = close(fd) == 0 && ok;
    ok = ok && rename(tmp.c_str(), path.c_str()) == 0;
    if (!ok) unlink(tmp.c_str());
    return ok;
}
