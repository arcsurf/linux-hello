// linux-hellod: owns the camera and the face templates. Clients talk to it over
// a Unix socket with one text request per connection:
//
//   AUTH <user>                    -> INFO scanning, INFO <hint>* , OK | ERR <reason>
//   LIST <user>                    -> FACE <id> <created> <camera> <label>* , OK
//   DEVICES                        -> DEVICE <path> <ir|rgb> <flags> <id> <name>* , OK
//   ENROLL <user> <0|1> <label>    -> PROGRESS <n> <total> | INFO <hint> | FRAME <jpeg> , OK <id>
//   REMOVE <user> <id|all>         -> OK
//   TEST <user>                    -> SCORE <similarity> <threshold> | INFO <hint> , OK
//
// AUTH and LIST are open to root and to the user concerned (screen lockers run
// unprivileged); ENROLL, REMOVE and TEST are root only.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

#include <poll.h>
#include <pwd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <opencv2/core/utils/logger.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "camera.h"
#include "common.h"
#include "engine.h"
#include "store.h"

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;
using std::chrono::seconds;

namespace {

constexpr int ENROLL_SAMPLES = 15;
constexpr int MAX_FACES = 10;
constexpr int MAX_CLIENTS = 16;
constexpr int MISMATCH_LIMIT = 20;  // frames with a wrong face before giving up

std::string envOr(const char *name, const char *def) {
#ifdef LH_TESTING
    if (const char *v = getenv(name)) return v;
#else
    (void)name;
#endif
    return def;
}

struct Session {
    std::unique_ptr<Camera> camera;
    CameraInfo info;
    cv::Mat frame, previous;
    // Reads the next frame, keeping the one before it for the liveness check.
    bool next() {
        previous = frame;
        frame = cv::Mat();
        return camera->read(frame, 1000);
    }
};

struct Failures {
    int count = 0;
    Clock::time_point until{};
};

class Service {
public:
    Service() : store_(envOr("LH_TEST_STATE", LH_STATE_DIR)) {}

    void warmUp() {
        std::lock_guard<std::timed_mutex> l(camera_);
        engine();
    }

    bool anyLockout() {
        std::lock_guard<std::mutex> l(failLock_);
        return std::any_of(failures_.begin(), failures_.end(), [](auto &f) { return Clock::now() < f.second.until; });
    }

    void handle(LineSocket &s) {
        ucred peer{};
        socklen_t len = sizeof peer;
        if (getsockopt(s.fd(), SOL_SOCKET, SO_PEERCRED, &peer, &len) != 0) return;
        std::string line;
        if (!s.recv(line, 5000, 1024)) return;
        auto args = split(line);
        std::string result = args.empty() ? "ERR bad-request" : dispatch(s, peer.uid, args, line);
        s.send(result);
    }

private:
    std::string dispatch(LineSocket &s, uid_t peer, const std::vector<std::string> &a, const std::string &line) {
        const std::string &cmd = a[0];
#ifdef LH_TESTING
        const bool root = peer == 0 || peer == getuid();
#else
        const bool root = peer == 0;
#endif
        if (cmd == "DEVICES" && a.size() == 1) return devices(s);
        if (a.size() < 2 || !validUserName(a[1])) return "ERR bad-request";
        const std::string user = a[1];
        passwd pw{}, *found = nullptr;
        std::vector<char> buf(65536);
        if (getpwnam_r(user.c_str(), &pw, buf.data(), buf.size(), &found) != 0 || !found) return "ERR unknown-user";
        const uid_t uid = pw.pw_uid;
        if (!root && peer != uid) return "ERR not-allowed";
        if (cmd == "AUTH" && a.size() == 2) return authenticate(s, uid, user);
        if (cmd == "LIST" && a.size() == 2) return list(s, uid, user);
        if (!root) return "ERR not-allowed";
        if (cmd == "ENROLL" && a.size() >= 3) {
            // The label is everything after the third word.
            size_t at = 0;
            for (int i = 0; i < 3; i++) at = line.find_first_of(" \t", line.find_first_not_of(" \t", at));
            std::string label = at == std::string::npos ? "" : trim(line.substr(at));
            return enroll(s, uid, user, a[2] == "1", label);
        }
        if (cmd == "REMOVE" && a.size() == 3) return remove(uid, user, a[2]);
        if (cmd == "TEST" && a.size() == 2) return test(s, uid, user);
        return "ERR bad-request";
    }

    Engine &engine() {
        if (!engine_) engine_ = std::make_unique<Engine>(envOr("LH_TEST_MODELS", LH_MODEL_DIR));
        return *engine_;
    }

    // Opens the first working camera; with `only`, restricted to those ids.
    std::string open(Session &out, const Config &cfg, const std::vector<FaceTemplate> *only) {
        std::string error = "no-camera";
        for (auto &c : candidateCameras(cfg)) {
            if (only && std::none_of(only->begin(), only->end(), [&](auto &t) { return t.camera == c.id; })) continue;
            out.camera = Camera::open(c, cfg, error);
            if (out.camera) {
                out.info = c;
                return "";
            }
        }
        return "ERR " + error;
    }

    // Best score over the enrolled faces, each judged on its own samples.
    static double bestScore(const Embedding &e, const std::vector<FaceTemplate> &faces, const std::string &camera) {
        double best = -1;
        for (auto &t : faces)
            if (t.camera == camera) best = std::max(best, similarity(e, t.samples));
        return best;
    }

    std::string authenticate(LineSocket &s, uid_t uid, const std::string &user) {
        const Config cfg = Config::load(envOr("LH_TEST_CONFIG", LH_CONFIG));
        if (lockedOut(uid)) return "ERR locked-out";
        std::unique_lock<std::timed_mutex> lock(camera_, seconds(3));
        if (!lock) return "ERR camera-busy";
        const auto faces = faces_(uid, user);
        if (faces.empty()) return "ERR not-enrolled";
        Session cam;
        std::string err = open(cam, cfg, &faces);
        if (!err.empty()) return err;
        const double threshold = cam.info.infrared ? cfg.thresholdIr : cfg.thresholdRgb;
        const bool strobe = cfg.liveness && cam.camera->strobing();
        const auto deadline = Clock::now() + seconds(cfg.timeout);
        s.send("INFO scanning");
        int matches = 0, mismatches = 0;
        FrameResult hint = FrameResult::Ok;
        while (Clock::now() < deadline && mismatches < MISMATCH_LIMIT) {
            if (s.peerClosed()) return "ERR cancelled";
            if (!cam.next()) continue;
            FaceSample f = engine().process(cam.frame, cam.previous, strobe, false);
            if (f.result != FrameResult::Ok) {
                // Every other frame is dark while strobing, so that is no news.
                bool dark = strobe && (f.result == FrameResult::NoFace || f.result == FrameResult::NotLive);
                if (!dark && f.result != hint) s.send(std::string("INFO ") + hintName(hint = f.result));
                continue;
            }
            if (bestScore(f.embedding, faces, cam.info.id) >= threshold) {
                if (++matches >= cfg.minMatches) {
                    failed(uid, cfg, false);
                    logLine("info", "face accepted for " + user);
                    return "OK";
                }
            } else {
                matches = 0;
                mismatches++;
            }
        }
        if (mismatches >= 3) {
            failed(uid, cfg, true);
            logLine("notice", "face rejected for " + user);
            return "ERR not-recognized";
        }
        return "ERR no-face";
    }

    std::string enroll(LineSocket &s, uid_t uid, const std::string &user, bool preview, std::string label) {
        const Config cfg = Config::load(envOr("LH_TEST_CONFIG", LH_CONFIG));
        std::unique_lock<std::timed_mutex> lock(camera_, seconds(3));
        if (!lock) return "ERR camera-busy";
        auto faces = faces_(uid, user);
        if (faces.size() >= size_t(MAX_FACES)) return "ERR too-many-faces";
        Session cam;
        std::string err = open(cam, cfg, nullptr);
        if (!err.empty()) return err;
        const bool strobe = cfg.liveness && cam.camera->strobing();
        FaceTemplate t;
        t.created = long(time(nullptr));
        t.camera = cam.info.id;
        for (char &c : label)
            if ((unsigned char)c < 32 || c == 127) c = ' ';
        t.label = label.substr(0, 64);

        auto deadline = Clock::now() + seconds(60);
        auto lastSample = Clock::time_point{}, lastFrame = lastSample, lastHint = lastSample;
        s.send("PROGRESS 0 " + std::to_string(ENROLL_SAMPLES));
        while (Clock::now() < deadline) {
            if (s.peerClosed()) return "ERR cancelled";
            if (!cam.next()) continue;
            FaceSample f = engine().process(cam.frame, cam.previous, strobe, true);
            auto now = Clock::now();
            bool lit = !strobe || f.result == FrameResult::Ok ||
                       (!cam.previous.empty() && cv::mean(cam.frame)[0] >= cv::mean(cam.previous)[0]);
            if (preview && lit && now - lastFrame > milliseconds(80)) {
                lastFrame = now;
                if (!sendPreview(s, cam.frame)) return "ERR cancelled";
            }
            if (f.result != FrameResult::Ok) {
                if (lit && now - lastHint > milliseconds(700) && now - lastSample > milliseconds(700)) {
                    lastHint = now;
                    s.send(std::string("INFO ") + hintName(f.result));
                }
                continue;
            }
            if (now - lastSample < milliseconds(250)) continue;
            // Everything enrolled together must be the same person.
            if (!t.samples.empty() && similarity(f.embedding, t.samples) < 0.35) {
                s.send("INFO different-face");
                continue;
            }
            lastSample = now;
            t.samples.push_back(f.embedding);
            if (!s.send("PROGRESS " + std::to_string(t.samples.size()) + " " + std::to_string(ENROLL_SAMPLES)))
                return "ERR cancelled";
            if (t.samples.size() == size_t(ENROLL_SAMPLES)) {
                std::lock_guard<std::mutex> l(storeLock_);
                faces = store_.load(uid, user);  // it may have changed meanwhile
                t.id = 1;
                for (auto &o : faces) t.id = std::max(t.id, o.id + 1);
                faces.push_back(t);
                if (!store_.save(uid, user, faces)) return "ERR storage";
                logLine("notice", "enrolled face " + std::to_string(t.id) + " for " + user);
                return "OK " + std::to_string(t.id);
            }
        }
        return "ERR timeout";
    }

    static bool sendPreview(LineSocket &s, const cv::Mat &frame) {
        cv::Mat small;
        double k = 400.0 / frame.cols;
        cv::resize(frame, small, {}, k, k, cv::INTER_AREA);
        std::vector<uint8_t> jpg;
        cv::imencode(".jpg", small, jpg, {cv::IMWRITE_JPEG_QUALITY, 75});
        return s.send("FRAME " + base64(jpg.data(), jpg.size()));
    }

    std::string test(LineSocket &s, uid_t uid, const std::string &user) {
        const Config cfg = Config::load(envOr("LH_TEST_CONFIG", LH_CONFIG));
        std::unique_lock<std::timed_mutex> lock(camera_, seconds(3));
        if (!lock) return "ERR camera-busy";
        const auto faces = faces_(uid, user);
        if (faces.empty()) return "ERR not-enrolled";
        Session cam;
        std::string err = open(cam, cfg, &faces);
        if (!err.empty()) return err;
        const double threshold = cam.info.infrared ? cfg.thresholdIr : cfg.thresholdRgb;
        const bool strobe = cfg.liveness && cam.camera->strobing();
        const auto deadline = Clock::now() + seconds(10);
        while (Clock::now() < deadline && !s.peerClosed()) {
            if (!cam.next()) continue;
            FaceSample f = engine().process(cam.frame, cam.previous, strobe, false);
            char out[96];
            if (f.result == FrameResult::Ok)
                snprintf(out, sizeof out, "SCORE %.3f %.3f", bestScore(f.embedding, faces, cam.info.id), threshold);
            else if (strobe && (f.result == FrameResult::NoFace || f.result == FrameResult::NotLive))
                continue;
            else
                snprintf(out, sizeof out, "INFO %s", hintName(f.result));
            if (!s.send(out)) break;
        }
        return "OK";
    }

    std::string list(LineSocket &s, uid_t uid, const std::string &user) {
        for (auto &t : faces_(uid, user))
            s.send("FACE " + std::to_string(t.id) + " " + std::to_string(t.created) + " " + t.camera + " " + t.label);
        return "OK";
    }

    std::string remove(uid_t uid, const std::string &user, const std::string &which) {
        std::lock_guard<std::mutex> l(storeLock_);
        auto faces = store_.load(uid, user);
        auto end = std::remove_if(faces.begin(), faces.end(), [&](const FaceTemplate &t) {
            return which == "all" || std::to_string(t.id) == which;
        });
        if (end == faces.end() && which != "all") return "ERR no-such-face";
        faces.erase(end, faces.end());
        return store_.save(uid, user, faces) ? "OK" : "ERR storage";
    }

    std::string devices(LineSocket &s) {
        for (auto &c : listCameras()) {
            std::string flags;
            if (c.faceAuth) flags += "hello,";
            if (c.builtin) flags += "builtin,";
            if (c.isVirtual) flags += "virtual,";
            for (auto f : c.formats) flags += fourccName(f) + ",";
            flags.pop_back();
            s.send("DEVICE " + c.path + (c.infrared ? " ir " : " rgb ") + flags + " " + c.id + " " + c.name);
        }
        return "OK";
    }

    std::vector<FaceTemplate> faces_(uid_t uid, const std::string &user) {
        std::lock_guard<std::mutex> l(storeLock_);
        return store_.load(uid, user);
    }

    bool lockedOut(uid_t uid) {
        std::lock_guard<std::mutex> l(failLock_);
        return Clock::now() < failures_[uid].until;
    }

    void failed(uid_t uid, const Config &cfg, bool failure) {
        std::lock_guard<std::mutex> l(failLock_);
        Failures &f = failures_[uid];
        if (!failure) f = Failures{};
        else if (++f.count >= cfg.maxFailures) f = Failures{0, Clock::now() + seconds(cfg.lockoutSeconds)};
    }

    Store store_;
    std::unique_ptr<Engine> engine_;  // guarded by camera_
    std::timed_mutex camera_;
    std::mutex storeLock_, failLock_;
    std::map<uid_t, Failures> failures_;
};

int listenSocket(bool &activated) {
    const char *pid = getenv("LISTEN_PID"), *fds = getenv("LISTEN_FDS");
    activated = pid && fds && atoi(pid) == getpid() && atoi(fds) == 1;
    if (activated) return 3;
    const std::string path = envOr("LH_TEST_SOCKET", LH_SOCKET);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un sa{};
    sa.sun_family = AF_UNIX;
    if (fd < 0 || path.size() >= sizeof sa.sun_path) return -1;
    memcpy(sa.sun_path, path.c_str(), path.size() + 1);
    mkdir(path.substr(0, path.rfind('/')).c_str(), 0755);
    unlink(path.c_str());
    if (bind(fd, reinterpret_cast<sockaddr *>(&sa), sizeof sa) || chmod(path.c_str(), 0666) || listen(fd, 16)) return -1;
    return fd;
}

}  // namespace

int main() {
    signal(SIGPIPE, SIG_IGN);
    cv::utils::logging::setLogLevel(cv::utils::logging::LOG_LEVEL_ERROR);
    bool activated = false;
    int fd = listenSocket(activated);
    if (fd < 0) {
        logLine("error", std::string("cannot listen: ") + strerror(errno));
        return 1;
    }
    // Never destroyed: detached client threads may outlive main's scope.
    static Service &service = *new Service;
    static std::atomic<int> clients{0};
    clients++;
    std::thread([] {
        try {
            service.warmUp();
        } catch (const std::exception &e) {
            logLine("error", std::string("cannot load the models: ") + e.what());
            _exit(1);
        }
        clients--;
    }).detach();

    auto idleSince = Clock::now();
    for (;;) {
        pollfd p{fd, POLLIN, 0};
        int r = poll(&p, 1, 5000);
        if (clients > 0) idleSince = Clock::now();
        if (r < 0 && errno != EINTR) return 1;
        if (r <= 0) {
            if (activated && !service.anyLockout() && Clock::now() - idleSince > std::chrono::minutes(10)) _exit(0);
            continue;
        }
        int c = accept4(fd, nullptr, nullptr, SOCK_CLOEXEC);
        if (c < 0) continue;
        idleSince = Clock::now();
        timeval tv{5, 0};  // a client that stops reading must not hold the camera
        setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        if (clients >= MAX_CLIENTS) {
            close(c);
            continue;
        }
        clients++;
        std::thread([c] {
            LineSocket s(c);
            try {
                service.handle(s);
            } catch (const std::exception &e) {
                logLine("error", e.what());
                s.send("ERR internal");
            }
            clients--;
        }).detach();
    }
}
