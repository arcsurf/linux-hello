// V4L2 camera discovery and capture, including Windows Hello IR illumination.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "common.h"

struct CameraInfo {
    std::string path;       // /dev/videoN
    std::string name;
    std::string id;         // usb "vvvv:pppp:ir", or a name-based id for other buses
    bool infrared = false;
    bool faceAuth = false;  // implements Microsoft's face authentication control
    bool builtin = false;   // USB port reported as "fixed"
    bool isVirtual = false; // e.g. v4l2loopback
    std::vector<uint32_t> formats;
};

std::string fourccName(uint32_t f);
std::vector<CameraInfo> listCameras();

// Usable cameras in order of preference, honouring the configuration.
std::vector<CameraInfo> candidateCameras(const Config &cfg);

// Converts one raw frame to 8-bit grey (infrared) or BGR (colour). Returns an
// empty Mat for truncated or unsupported data.
cv::Mat decodeFrame(uint32_t fourcc, const uint8_t *data, size_t len, int w, int h, int stride,
                    bool grey);

class Camera {
public:
    virtual ~Camera() = default;
    virtual bool read(cv::Mat &frame, int timeoutMs) = 0;
    // True when the camera was put in alternating-illumination mode.
    virtual bool strobing() const = 0;
    static std::unique_ptr<Camera> open(const CameraInfo &info, const Config &cfg, std::string &error);
};
