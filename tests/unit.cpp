#include <cstdio>
#include <cstdlib>
#include <fstream>

#include <linux/videodev2.h>
#include <sys/stat.h>
#include <unistd.h>

#include "camera.h"
#include "common.h"
#include "engine.h"
#include "msxu.h"
#include "pamconf.h"
#include "store.h"

static int failures = 0;
#define CHECK(x) \
    do { \
        if (!(x)) failures++, printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
    } while (0)

static std::string tmpDir() {
    char t[] = "/tmp/lh-unit-XXXXXX";
    return mkdtemp(t);
}

static void put(const std::string &p, const std::string &s) { std::ofstream(p) << s; }
static std::string get(const std::string &p) {
    std::ifstream f(p);
    return {std::istreambuf_iterator<char>(f), {}};
}

static void testMsxu() {
    // Two VideoControl interfaces; only number 2 carries the MSXU (Lenovo 500 layout).
    std::vector<uint8_t> d = {9, 4, 0, 0, 1, 14, 1, 0, 0,
                              9, 4, 2, 0, 1, 14, 1, 0, 0,
                              28, 0x24, 6, 7, 0xdc, 0x95, 0x3f, 0x0f, 0x32, 0x26, 0x4e, 0x4c, 0x92, 0xc9, 0xa0, 0x47,
                              0x82, 0xf4, 0x3b, 0xc8, 4, 1, 2, 4, 0xe0, 1, 0, 0};
    uint32_t c = 0;
    CHECK(findMsxu(d, 2, c) == 7);
    CHECK(c == 0x1e0);
    CHECK(findMsxu(d, 0, c) == -1);
    for (size_t n = 0; n < d.size(); n++) findMsxu({d.begin(), d.begin() + long(n)}, 2, c);  // truncated input
    CHECK(findMsxu({0, 0, 0, 0}, 0, c) == -1);

    std::vector<uint8_t> out;
    bool alt = false;
    CHECK(buildFaceAuthPayload({1, 3, 3, 0, 0, 0, 0, 0, 0}, out, alt));
    CHECK((out == std::vector<uint8_t>{1, 3, 2, 0, 0, 0, 0, 0, 0}) && alt);
    CHECK(buildFaceAuthPayload({1, 3, 5, 0, 0, 0, 0, 0, 0}, out, alt));
    CHECK(out[2] == 4 && !alt);
    CHECK(!buildFaceAuthPayload({1, 3, 1, 0, 0, 0, 0, 0, 0}, out, alt));
    CHECK(!buildFaceAuthPayload({2, 3, 3, 0, 0, 0, 0, 0, 0}, out, alt));  // claims more entries than sent
    CHECK(!buildFaceAuthPayload({}, out, alt));
}

static void testFormats() {
    const int w = 8, h = 4;
    auto check = [&](uint32_t f, std::vector<uint8_t> buf, int stride, int want) {
        cv::Mat m = decodeFrame(f, buf.data(), buf.size(), w, h, stride, true);
        CHECK(m.rows == h && m.cols == w && m.type() == CV_8UC1);
        if (!m.empty() && std::abs(m.at<uint8_t>(3, 7) - want) > 2)
            failures++, printf("FAIL %s: %d != %d\n", fourccName(f).c_str(), m.at<uint8_t>(3, 7), want);
        CHECK(decodeFrame(f, buf.data(), buf.size() / 2, w, h, stride, true).empty());
    };
    auto fill16 = [&](uint16_t v) {
        std::vector<uint8_t> b;
        for (int i = 0; i < w * h; i++) b.push_back(uint8_t(v)), b.push_back(uint8_t(v >> 8));
        return b;
    };
    check(V4L2_PIX_FMT_GREY, std::vector<uint8_t>(12 * h, 90), 12, 90);
    check(V4L2_PIX_FMT_Y8I, std::vector<uint8_t>(w * h * 2, 90), 0, 90);
    check(V4L2_PIX_FMT_Y10, fill16(90 << 2), 0, 90);
    check(V4L2_PIX_FMT_Y12, fill16(90 << 4), 0, 90);
    check(V4L2_PIX_FMT_Y16, fill16(90 << 8), 0, 90);
    check(V4L2_PIX_FMT_Y16, fill16(90 << 2), 0, 90);  // 10 significant bits
    check(v4l2_fourcc('Y', '1', '0', 'P'), std::vector<uint8_t>(10 * h, 90), 0, 90);
    check(V4L2_PIX_FMT_YUYV, std::vector<uint8_t>(w * h * 2, 90), 0, 90);
    check(V4L2_PIX_FMT_NV12, std::vector<uint8_t>(w * h * 3 / 2, 90), 0, 90);
    uint8_t junk[16] = {0xff, 0xd8, 1, 2, 3};
    CHECK(decodeFrame(V4L2_PIX_FMT_MJPEG, junk, sizeof junk, w, h, 0, true).empty());
}

static void testLiveness() {
    cv::Mat dark(10, 10, CV_8UC1, cv::Scalar(20)), lit(10, 10, CV_8UC1, cv::Scalar(80));
    cv::Rect all(0, 0, 10, 10);
    CHECK(illuminationGain(lit, dark, all) == 60);
    CHECK(illuminationGain(dark, lit, all) == -60);
    CHECK(illuminationGain(lit, lit, all) == 0);
    CHECK(illuminationGain(lit, {}, all) == 0);
}

static void testStore() {
    std::string dir = tmpDir();
    Store s(dir);
    FaceTemplate t;
    t.id = 3, t.created = 42, t.camera = "1:2:ir", t.label = "with glasses";
    t.samples = {{1.f, 0.f}, {0.5f, -0.25f}};
    CHECK(s.save(1000, "ana", {t}));
    auto r = s.load(1000, "ana");
    CHECK(r.size() == 1 && r[0].id == 3 && r[0].label == "with glasses" && r[0].samples == t.samples);
    CHECK(s.load(1000, "eva").empty());
    CHECK(s.load(1001, "ana").empty());
    struct stat st{};
    CHECK(stat((dir + "/1000").c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
    put(dir + "/1000", "linux-hello 1 ana\nface 1 1 cam x\nsample AAAA\n");
    CHECK(s.load(1000, "ana").empty());
    CHECK(s.save(1000, "ana", {}) && access((dir + "/1000").c_str(), F_OK) != 0);
    CHECK(similarity({1.f, 0.f}, {{1.f, 0.f}, {1.f, 0.f}, {1.f, 0.f}, {0.f, 1.f}}) == 1);
    CHECK(similarity({1.f}, {{1.f, 0.f}}) == -1);
}

static void testPam() {
    PamPaths p;
    std::string root = tmpDir(), error;
    p.etc = root + "/etc";
    p.vendor = {root + "/usr"};
    mkdir(p.etc.c_str(), 0755), mkdir(p.vendor[0].c_str(), 0755);
    const std::string sudo = "#%PAM-1.0\nauth       include      system-auth\naccount    include      system-auth\n";
    const std::string gdm = "auth requisite pam_nologin.so\n@include common-auth\nauth optional pam_gnome_keyring.so\n";
    put(p.etc + "/sudo", sudo);
    put(p.etc + "/gdm-password", gdm);
    put(p.vendor[0] + "/polkit-1", sudo);
    put(p.etc + "/sshd", sudo);
    CHECK(pamServices("sudo", p, error) == std::vector<std::string>{"sudo"});
    CHECK(pamServices("all", p, error).size() == 3 && error.empty());
    for (const char *bad : {"sshd", "system-auth", "../sudo", "nope"}) {
        error.clear();
        CHECK(pamServices(bad, p, error).empty() && !error.empty());
    }
    for (const char *s : {"sudo", "gdm-password", "polkit-1"}) {
        CHECK(pamEnable(s, p, error) && pamEnabled(s, p));
        std::string once = get(p.etc + "/" + s);
        CHECK(pamEnable(s, p, error) && get(p.etc + "/" + s) == once);
    }
    std::string g = get(p.etc + "/gdm-password");
    CHECK(g.find("pam_nologin") < g.find("pam_linux_hello") && g.find("pam_linux_hello") < g.find("common-auth"));
    CHECK(pamEnabledServices(p).size() == 3);
    for (const char *s : {"sudo", "gdm-password", "polkit-1"}) CHECK(pamDisable(s, p, error));
    CHECK(get(p.etc + "/sudo") == sudo && get(p.etc + "/gdm-password") == gdm);
    CHECK(access((p.etc + "/polkit-1").c_str(), F_OK) != 0);
    bool ok = true;
    pamInsert("account required pam_permit.so\n", ok);
    CHECK(!ok);
}

static void testCommon() {
    std::vector<uint8_t> v, in = {0, 1, 2, 250, 255};
    for (size_t n = 0; n <= in.size(); n++) {
        CHECK(unbase64(base64(in.data(), n), v) && v == std::vector<uint8_t>(in.begin(), in.begin() + long(n)));
    }
    CHECK(!unhex("abc", v) && !unhex("zz", v) && unhex("0aFF", v) && v[1] == 255);
    CHECK(validUserName("ana.b") && !validUserName("a b") && !validUserName("../x") && !validUserName(""));
    std::string f = tmpDir() + "/c";
    put(f, "# x\nallow_rgb = true\nthreshold_ir = 7\ntimeout=9\n");
    Config c = Config::load(f);
    CHECK(c.allowRgb && c.thresholdIr == Config().thresholdIr && c.timeout == 9);
}

int main() {
    testCommon(), testMsxu(), testFormats(), testLiveness(), testStore(), testPam();
    printf("%s\n", failures ? "unit tests FAILED" : "unit tests passed");
    return failures != 0;
}
