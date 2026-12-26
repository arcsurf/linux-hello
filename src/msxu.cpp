#include "msxu.h"

#include <cstring>
#include <fstream>
#include <iterator>

#include <linux/usb/video.h>
#include <linux/uvcvideo.h>
#include <sys/ioctl.h>

#include "common.h"

namespace {
// {0F3F95DC-2632-4C4E-92C9-A04782F43BC8} in descriptor byte order
const uint8_t MSXU_GUID[16] = {0xdc, 0x95, 0x3f, 0x0f, 0x32, 0x26, 0x4e, 0x4c,
                               0x92, 0xc9, 0xa0, 0x47, 0x82, 0xf4, 0x3b, 0xc8};
constexpr uint8_t FACE_AUTHENTICATION = 0x06;
constexpr uint8_t IR_TORCH = 0x0a;

std::vector<uint8_t> readBinary(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

int findInDevice(const std::string &sysfsDevice, uint32_t &controls) {
    std::string num = readSmallFile(sysfsDevice + "/bInterfaceNumber");
    if (num.empty()) return -1;
    int iface = int(strtol(num.c_str(), nullptr, 16));
    return findMsxu(readBinary(sysfsDevice + "/../descriptors"), iface, controls);
}
}  // namespace

int findMsxu(const std::vector<uint8_t> &d, int controlInterface, uint32_t &controls) {
    bool inside = false;
    controls = 0;
    for (size_t i = 0; i + 2 <= d.size();) {
        size_t len = d[i];
        if (len < 2 || i + len > d.size()) break;
        const uint8_t *p = &d[i];
        if (p[1] == 0x04 && len >= 9) {  // INTERFACE: number, class video, subclass control
            inside = p[2] == controlInterface && p[5] == 0x0e && p[6] == 0x01;
        } else if (inside && len >= 24 && p[1] == 0x24 && p[2] == 0x06 &&
                   !memcmp(p + 4, MSXU_GUID, 16)) {  // CS_INTERFACE / EXTENSION_UNIT
            size_t pins = p[21];
            size_t at = 22 + pins;
            if (at < len) {
                size_t size = p[at];
                for (size_t b = 0; b < size && b < 4 && at + 1 + b < len; b++)
                    controls |= uint32_t(p[at + 1 + b]) << (8 * b);
            }
            return p[3];
        }
        i += len;
    }
    return -1;
}

bool buildFaceAuthPayload(const std::vector<uint8_t> &max, std::vector<uint8_t> &out, bool &alternating) {
    alternating = false;
    if (max.empty()) return false;
    size_t n = max[0];
    if (!n || max.size() < 1 + n * 8) return false;
    out.assign(max.size(), 0);
    out[0] = max[0];
    bool any = false;
    for (size_t e = 0; e < n; e++) {
        size_t at = 1 + e * 8;
        uint8_t caps = max[at + 1];
        out[at] = max[at];
        if (caps & 0x02) {
            out[at + 1] = 0x02;
            alternating = any = true;
        } else if (caps & 0x04) {
            out[at + 1] = 0x04;
            any = true;
        } else {
            out[at + 1] = 0x01;
        }
    }
    return any;
}

bool hasFaceAuthControl(const std::string &sysfsDevice) {
    uint32_t controls = 0;
    return findInDevice(sysfsDevice, controls) >= 0 && (controls & 1u << (FACE_AUTHENTICATION - 1));
}

bool IrEmitter::query(uint8_t selector, uint8_t request, std::vector<uint8_t> &data) {
    uvc_xu_control_query q{};
    q.unit = unit_;
    q.selector = selector;
    q.query = request;
    q.size = uint16_t(data.size());
    q.data = data.data();
    return ioctl(fd_, UVCIOC_CTRL_QUERY, &q) == 0;
}

bool IrEmitter::apply(uint8_t selector, std::vector<uint8_t> value) {
    std::vector<uint8_t> prev(value.size());
    bool havePrev = query(selector, UVC_GET_CUR, prev);
    if (!query(selector, UVC_SET_CUR, value)) return false;
    selector_ = selector;
    if (havePrev) previous_ = prev;
    return active_ = true;
}

IrEmitter::IrEmitter(int fd, const std::string &sysfsDevice, const std::string &custom) : fd_(fd) {
    if (!custom.empty()) {
        unsigned unit = 0, sel = 0;
        char hex[1025] = "";
        std::vector<uint8_t> value;
        if (sscanf(custom.c_str(), "%u:%u:%1024s", &unit, &sel, hex) == 3 && unit < 256 && sel < 256 &&
            unhex(hex, value)) {
            unit_ = uint8_t(unit);
            if (!apply(uint8_t(sel), value)) logLine("warning", "ir_control was rejected by the camera");
        } else {
            logLine("warning", "ir_control must look like unit:selector:hexbytes");
        }
        return;
    }
    uint32_t controls = 0;
    int unit = findInDevice(sysfsDevice, controls);
    if (unit < 0) return;
    unit_ = uint8_t(unit);
    auto length = [&](uint8_t selector) {
        std::vector<uint8_t> len(2);
        return query(selector, UVC_GET_LEN, len) ? size_t(len[0] | len[1] << 8) : size_t(0);
    };
    if (controls & 1u << (FACE_AUTHENTICATION - 1)) {
        std::vector<uint8_t> max(length(FACE_AUTHENTICATION)), value;
        bool alternating = false;
        if (!max.empty() && query(FACE_AUTHENTICATION, UVC_GET_MAX, max) &&
            buildFaceAuthPayload(max, value, alternating) && apply(FACE_AUTHENTICATION, value)) {
            alternating_ = alternating;
            return;
        }
    }
    if ((controls & 1u << (IR_TORCH - 1)) && length(IR_TORCH) == 8) {
        std::vector<uint8_t> max(8), value(8);
        if (!query(IR_TORCH, UVC_GET_MAX, max)) return;
        if (!query(IR_TORCH, UVC_GET_DEF, value)) value = max;
        uint8_t mode = max[0] & 0x04 ? 0x04 : 0x02;
        value[0] = mode;
        value[1] = value[2] = value[3] = 0;
        if (!(value[4] | value[5] | value[6] | value[7])) std::copy(max.begin() + 4, max.end(), value.begin() + 4);
        if (apply(IR_TORCH, value)) alternating_ = mode == 0x04;
    }
}

IrEmitter::~IrEmitter() {
    if (active_ && !previous_.empty()) query(selector_, UVC_SET_CUR, previous_);
}
