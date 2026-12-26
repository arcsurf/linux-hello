#include "camera.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>

#include <dirent.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "msxu.h"

#ifndef V4L2_PIX_FMT_Y10P
#define V4L2_PIX_FMT_Y10P v4l2_fourcc('Y', '1', '0', 'P')
#endif

namespace {

int xioctl(int fd, unsigned long req, void *arg) {
    int r;
    do r = ioctl(fd, req, arg);
    while (r < 0 && errno == EINTR);
    return r;
}

// Formats we can decode, best first. The mono ones only come from IR sensors.
const uint32_t MONO[] = {V4L2_PIX_FMT_GREY, V4L2_PIX_FMT_Y8I, V4L2_PIX_FMT_Y10, V4L2_PIX_FMT_Y10P,
                         V4L2_PIX_FMT_Y12, V4L2_PIX_FMT_Y16};
const uint32_t OTHER[] = {V4L2_PIX_FMT_YUYV, V4L2_PIX_FMT_UYVY, V4L2_PIX_FMT_NV12,
                          V4L2_PIX_FMT_MJPEG, V4L2_PIX_FMT_JPEG, V4L2_PIX_FMT_BGR24, V4L2_PIX_FMT_RGB24};

template <size_t N>
bool contains(const uint32_t (&a)[N], uint32_t f) {
    return std::find(a, a + N, f) != a + N;
}

bool nameSaysInfrared(std::string s) {
    for (char &c : s) c = isalnum((unsigned char)c) ? char(tolower((unsigned char)c)) : ' ';
    s = " " + s + " ";
    return s.find(" ir ") != std::string::npos || s.find("infrared") != std::string::npos ||
           s.find(" hello ") != std::string::npos;
}

std::vector<cv::Size> frameSizes(int fd, uint32_t fourcc) {
    std::vector<cv::Size> out;
    v4l2_frmsizeenum e{};
    e.pixel_format = fourcc;
    for (; out.size() < 256 && xioctl(fd, VIDIOC_ENUM_FRAMESIZES, &e) == 0; e.index++) {
        if (e.type != V4L2_FRMSIZE_TYPE_DISCRETE) {
            out.emplace_back(int(std::clamp(640u, e.stepwise.min_width, e.stepwise.max_width)),
                             int(std::clamp(480u, e.stepwise.min_height, e.stepwise.max_height)));
            break;
        }
        out.emplace_back(int(e.discrete.width), int(e.discrete.height));
    }
    return out;
}

// Around VGA is plenty for a face at arm's length and keeps detection fast.
cv::Size pickSize(const std::vector<cv::Size> &sizes) {
    cv::Size best(640, 480);
    double bestCost = 1e18;
    for (auto s : sizes) {
        double r = double(s.area()) / (640 * 480);
        double cost = r >= 1 ? r : 1.5 / std::max(r, 1e-6);
        if (cost < bestCost) bestCost = cost, best = s;
    }
    return best;
}

bool probe(const std::string &node, CameraInfo &info) {
    std::string sys = "/sys/class/video4linux/" + node;
    info.path = "/dev/" + node;
    int fd = open(info.path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    v4l2_capability cap{};
    bool ok = xioctl(fd, VIDIOC_QUERYCAP, &cap) == 0;
    uint32_t caps = cap.capabilities & V4L2_CAP_DEVICE_CAPS ? cap.device_caps : cap.capabilities;
    ok = ok && (caps & V4L2_CAP_VIDEO_CAPTURE) && (caps & V4L2_CAP_STREAMING);
    bool squareSensor = true;
    if (ok) {
        v4l2_fmtdesc f{};
        f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        for (; f.index < 64 && xioctl(fd, VIDIOC_ENUM_FMT, &f) == 0; f.index++) {
            if (!contains(MONO, f.pixelformat) && !contains(OTHER, f.pixelformat)) continue;
            info.formats.push_back(f.pixelformat);
            for (auto s : frameSizes(fd, f.pixelformat))
                if (s.width != s.height) squareSensor = false;
        }
    }
    close(fd);
    if (!ok || info.formats.empty()) return false;

    char real[PATH_MAX];
    if (realpath(sys.c_str(), real)) info.isVirtual = !strncmp(real, "/sys/devices/virtual/", 21);
    std::string dev = sys + "/device";
    std::string iface = readSmallFile(dev + "/interface");  // not truncated, unlike the V4L2 name
    info.name = iface.empty() ? readSmallFile(sys + "/name") : iface;
    info.faceAuth = hasFaceAuthControl(dev);
    bool mono = std::any_of(info.formats.begin(), info.formats.end(),
                            [](uint32_t f) { return contains(MONO, f); });
    bool jpeg = std::any_of(info.formats.begin(), info.formats.end(), [](uint32_t f) {
        return f == V4L2_PIX_FMT_MJPEG || f == V4L2_PIX_FMT_JPEG;
    });
    // Some Hello modules expose IR as YUYV/MJPEG: use the control, the name, or
    // the typical square-only IR sensor (340x340, 400x400).
    info.infrared = info.faceAuth || (mono && !jpeg) || nameSaysInfrared(info.name) || squareSensor;
    std::string vid = readSmallFile(dev + "/../idVendor"), pid = readSmallFile(dev + "/../idProduct");
    if (!vid.empty() && !pid.empty()) {
        info.id = vid + ":" + pid;
    } else {
        info.id = info.name;
        for (char &c : info.id)
            if (!isalnum((unsigned char)c)) c = '_';
    }
    info.id += info.infrared ? ":ir" : ":rgb";
    info.builtin = readSmallFile(dev + "/../removable") == "fixed";
    return true;
}

bool lidClosed() {
    const std::string base = "/proc/acpi/button/lid";
    bool closed = false;
    if (DIR *d = opendir(base.c_str())) {
        while (dirent *e = readdir(d))
            if (e->d_name[0] != '.' &&
                readSmallFile(base + "/" + e->d_name + "/state").find("closed") != std::string::npos)
                closed = true;
        closedir(d);
    }
    return closed;
}

class V4l2Camera : public Camera {
public:
    bool start(const CameraInfo &info, const Config &cfg, std::string &error) {
        grey_ = info.infrared;
        fd_ = ::open(info.path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd_ < 0) return error = errno == EBUSY ? "camera-busy" : "camera-open", false;
        if (!setFormat(info)) return error = errno == EBUSY ? "camera-busy" : "camera-format", false;
        if (info.infrared) {
            std::string sys = "/sys/class/video4linux/" + info.path.substr(info.path.rfind('/') + 1) + "/device";
            emitter_ = std::make_unique<IrEmitter>(fd_, sys, cfg.irControl);
        }
        v4l2_requestbuffers rb{};
        rb.count = 4;
        rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        rb.memory = V4L2_MEMORY_MMAP;
        if (xioctl(fd_, VIDIOC_REQBUFS, &rb) < 0 || rb.count < 2)
            return error = errno == EBUSY ? "camera-busy" : "camera-buffers", false;
        for (uint32_t i = 0; i < rb.count; i++) {
            v4l2_buffer b = buffer(i);
            if (xioctl(fd_, VIDIOC_QUERYBUF, &b) < 0) return error = "camera-buffers", false;
            void *p = mmap(nullptr, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, b.m.offset);
            if (p == MAP_FAILED) return error = "camera-buffers", false;
            maps_.push_back({p, b.length});
            if (xioctl(fd_, VIDIOC_QBUF, &b) < 0) return error = "camera-buffers", false;
        }
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        if (xioctl(fd_, VIDIOC_STREAMON, &type) < 0)
            return error = errno == EBUSY ? "camera-busy" : "camera-stream", false;
        return true;
    }

    ~V4l2Camera() override {
        if (fd_ < 0) return;
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        xioctl(fd_, VIDIOC_STREAMOFF, &type);
        for (auto &m : maps_) munmap(m.first, m.second);
        emitter_.reset();
        close(fd_);
    }

    bool read(cv::Mat &frame, int timeoutMs) override {
        pollfd p{fd_, POLLIN, 0};
        if (poll(&p, 1, timeoutMs) <= 0 || !(p.revents & POLLIN)) return false;
        v4l2_buffer b = buffer(0);
        if (xioctl(fd_, VIDIOC_DQBUF, &b) < 0) return false;
        bool ok = false;
        if (b.index < maps_.size() && !(b.flags & V4L2_BUF_FLAG_ERROR)) {
            size_t len = std::min<size_t>(b.bytesused, maps_[b.index].second);
            frame = decodeFrame(fourcc_, static_cast<uint8_t *>(maps_[b.index].first), len, w_, h_, stride_, grey_);
            ok = !frame.empty();
        }
        xioctl(fd_, VIDIOC_QBUF, &b);
        return ok;
    }

    bool strobing() const override { return emitter_ && emitter_->alternating(); }

private:
    static v4l2_buffer buffer(uint32_t index) {
        v4l2_buffer b{};
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        b.memory = V4L2_MEMORY_MMAP;
        b.index = index;
        return b;
    }

    bool setFormat(const CameraInfo &info) {
        auto has = [&](uint32_t f) {
            return std::find(info.formats.begin(), info.formats.end(), f) != info.formats.end();
        };
        uint32_t chosen = 0;
        if (info.infrared)
            for (uint32_t f : MONO)
                if (!chosen && has(f)) chosen = f;
        for (uint32_t f : OTHER)
            if (!chosen && has(f)) chosen = f;
        if (!chosen) return false;
        cv::Size size = pickSize(frameSizes(fd_, chosen));
        v4l2_format f{};
        f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        f.fmt.pix.width = uint32_t(size.width);
        f.fmt.pix.height = uint32_t(size.height);
        f.fmt.pix.pixelformat = chosen;
        f.fmt.pix.field = V4L2_FIELD_ANY;
        if (xioctl(fd_, VIDIOC_S_FMT, &f) < 0 || f.fmt.pix.pixelformat != chosen) return false;
        fourcc_ = chosen;
        w_ = int(f.fmt.pix.width);
        h_ = int(f.fmt.pix.height);
        stride_ = int(f.fmt.pix.bytesperline);
        v4l2_streamparm parm{};
        parm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        parm.parm.capture.timeperframe = {1, 30};
        xioctl(fd_, VIDIOC_S_PARM, &parm);
        return w_ > 0 && h_ > 0 && w_ <= 8192 && h_ <= 8192;
    }

    int fd_ = -1, w_ = 0, h_ = 0, stride_ = 0;
    uint32_t fourcc_ = 0;
    bool grey_ = false;
    std::unique_ptr<IrEmitter> emitter_;
    std::vector<std::pair<void *, size_t>> maps_;
};

#ifdef LH_TESTING
// Replays the images in LH_TEST_FRAMES in name order. Never compiled into packages.
class FileCamera : public Camera {
public:
    explicit FileCamera(const std::string &dir) {
        if (DIR *d = opendir(dir.c_str())) {
            while (dirent *e = readdir(d))
                if (e->d_name[0] != '.') files_.push_back(dir + "/" + e->d_name);
            closedir(d);
        }
        std::sort(files_.begin(), files_.end());
    }
    bool read(cv::Mat &frame, int) override {
        usleep(20000);
        if (files_.empty()) return false;
        frame = cv::imread(files_[next_++ % files_.size()], cv::IMREAD_GRAYSCALE);
        return !frame.empty();
    }
    bool strobing() const override { return true; }
private:
    std::vector<std::string> files_;
    size_t next_ = 0;
};
#endif

}  // namespace

std::string fourccName(uint32_t f) {
    std::string s;
    for (int i = 0; i < 4; i++) s += char(f >> (8 * i) & 0x7f);
    return trim(s);
}

cv::Mat decodeFrame(uint32_t fourcc, const uint8_t *data, size_t len, int w, int h, int stride, bool grey) {
    cv::Mat out;
    uint8_t *p = const_cast<uint8_t *>(data);
    // Wraps the buffer after checking it holds every row (the last may be short).
    auto wrap = [&](int type, int rows) {
        size_t row = size_t(w) * CV_ELEM_SIZE(type);
        size_t step = std::max(size_t(std::max(stride, 0)), row);
        if (len < step * size_t(rows - 1) + row) return cv::Mat();
        return cv::Mat(rows, w, type, p, step);
    };
    auto scaled = [&](int bits) {  // 16-bit little-endian samples with `bits` significant bits
        cv::Mat m = wrap(CV_16UC1, h), r;
        if (!m.empty()) m.convertTo(r, CV_8U, 1.0 / (1 << (bits - 8)));
        return r;
    };
    switch (fourcc) {
    case V4L2_PIX_FMT_GREY: out = wrap(CV_8UC1, h).clone(); break;
    case V4L2_PIX_FMT_Y8I: {  // interleaved stereo pair: keep the left image
        cv::Mat m = wrap(CV_8UC2, h);
        if (!m.empty()) cv::extractChannel(m, out, 0);
        break;
    }
    case V4L2_PIX_FMT_Y10: out = scaled(10); break;
    case V4L2_PIX_FMT_Y12: out = scaled(12); break;
    case V4L2_PIX_FMT_Y16: {
        // Often 10 or 12 significant bits in practice; scale by the actual peak.
        cv::Mat m = wrap(CV_16UC1, h);
        if (m.empty()) break;
        double peak = 0;
        cv::minMaxLoc(m, nullptr, &peak);
        out = scaled(peak < 1024 ? 10 : peak < 4096 ? 12 : 16);
        break;
    }
    case V4L2_PIX_FMT_Y10P: {  // 4 pixels in 5 bytes, high bits first
        size_t row = size_t(w) * 5 / 4, step = std::max(size_t(std::max(stride, 0)), row);
        if (len < step * size_t(h - 1) + row) break;
        out.create(h, w, CV_8UC1);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) out.at<uint8_t>(y, x) = data[step * size_t(y) + size_t(x / 4 * 5 + x % 4)];
        break;
    }
    case V4L2_PIX_FMT_YUYV: {
        cv::Mat m = wrap(CV_8UC2, h);
        if (!m.empty()) cv::cvtColor(m, out, grey ? cv::COLOR_YUV2GRAY_YUY2 : cv::COLOR_YUV2BGR_YUY2);
        break;
    }
    case V4L2_PIX_FMT_UYVY: {
        cv::Mat m = wrap(CV_8UC2, h);
        if (!m.empty()) cv::cvtColor(m, out, grey ? cv::COLOR_YUV2GRAY_UYVY : cv::COLOR_YUV2BGR_UYVY);
        break;
    }
    case V4L2_PIX_FMT_NV12: {
        cv::Mat m = wrap(CV_8UC1, h * 3 / 2);
        if (!m.empty()) cv::cvtColor(m, out, grey ? cv::COLOR_YUV2GRAY_NV12 : cv::COLOR_YUV2BGR_NV12);
        break;
    }
    case V4L2_PIX_FMT_MJPEG:
    case V4L2_PIX_FMT_JPEG:
        if (len > 4 && len < INT_MAX)
            out = cv::imdecode(cv::Mat(1, int(len), CV_8UC1, p), grey ? cv::IMREAD_GRAYSCALE : cv::IMREAD_COLOR);
        break;
    case V4L2_PIX_FMT_BGR24:
    case V4L2_PIX_FMT_RGB24: {
        cv::Mat m = wrap(CV_8UC3, h);
        if (m.empty()) break;
        bool rgb = fourcc == V4L2_PIX_FMT_RGB24;
        if (grey) cv::cvtColor(m, out, rgb ? cv::COLOR_RGB2GRAY : cv::COLOR_BGR2GRAY);
        else if (rgb) cv::cvtColor(m, out, cv::COLOR_RGB2BGR);
        else out = m.clone();
        break;
    }
    }
    return out;
}

std::vector<CameraInfo> listCameras() {
    std::vector<CameraInfo> out;
#ifdef LH_TESTING
    if (const char *dir = getenv("LH_TEST_FRAMES")) {
        CameraInfo i;
        i.path = std::string("file:") + dir;
        i.name = "Test IR Camera";
        i.id = "test:ir";
        i.infrared = i.faceAuth = true;
        return {i};
    }
#endif
    std::vector<std::string> nodes;
    if (DIR *d = opendir("/sys/class/video4linux")) {
        while (dirent *e = readdir(d))
            if (!strncmp(e->d_name, "video", 5)) nodes.push_back(e->d_name);
        closedir(d);
    }
    std::sort(nodes.begin(), nodes.end(), [](const std::string &a, const std::string &b) {
        return atoi(a.c_str() + 5) < atoi(b.c_str() + 5);
    });
    for (auto &n : nodes) {
        CameraInfo i;
        if (probe(n, i)) out.push_back(i);
    }
    return out;
}

std::vector<CameraInfo> candidateCameras(const Config &cfg) {
    std::vector<CameraInfo> out;
    bool lid = lidClosed();
    char want[PATH_MAX] = "";
    if (cfg.device != "auto" && !realpath(cfg.device.c_str(), want)) return out;
    for (auto &c : listCameras()) {
        if (*want) {
            if (c.path != want) continue;
        } else if (c.isVirtual) {
            continue;  // anything could be feeding it
        }
        if (!c.infrared && !cfg.allowRgb) continue;
        if (lid && c.builtin) continue;
        out.push_back(c);
    }
    std::stable_sort(out.begin(), out.end(), [](const CameraInfo &a, const CameraInfo &b) {
        auto rank = [](const CameraInfo &c) { return c.faceAuth * 4 + c.infrared * 2 + c.builtin; };
        return rank(a) > rank(b);
    });
    return out;
}

std::unique_ptr<Camera> Camera::open(const CameraInfo &info, const Config &cfg, std::string &error) {
#ifdef LH_TESTING
    if (info.path.compare(0, 5, "file:") == 0) return std::make_unique<FileCamera>(info.path.substr(5));
#endif
    auto cam = std::make_unique<V4l2Camera>();
    if (!cam->start(info, cfg, error)) return nullptr;
    return cam;
}
