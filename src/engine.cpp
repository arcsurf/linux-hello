#include "engine.h"

#include <algorithm>
#include <cmath>
#include <functional>

#include <opencv2/imgproc.hpp>

namespace {
constexpr int MIN_FACE = 70;          // pixels, at detection scale
constexpr double MIN_GAIN = 12;       // grey levels added by the emitter
constexpr float MAX_YAW = 0.45f;

// Stretches grey levels so that dim infrared faces use the whole range.
cv::Mat stretch(const cv::Mat &grey, const cv::Rect &area) {
    cv::Mat roi = grey(area);
    int hist[256] = {0};
    for (int y = 0; y < roi.rows; y++)
        for (int x = 0; x < roi.cols; x++) hist[roi.at<uint8_t>(y, x)]++;
    int total = roi.rows * roi.cols, lo = 0, hi = 255;
    for (int n = 0; lo < 255 && (n += hist[lo]) < total / 100; lo++) {}
    for (int n = 0; hi > 0 && (n += hist[hi]) < total / 100; hi--) {}
    double gain = std::min(255.0 / std::max(hi - lo, 1), 8.0);
    cv::Mat out;
    grey.convertTo(out, CV_8U, gain, -lo * gain);
    return out;
}
}  // namespace

const char *hintName(FrameResult r) {
    switch (r) {
    case FrameResult::NoFace: return "no-face";
    case FrameResult::TooFar: return "too-far";
    case FrameResult::NotFacing: return "not-facing";
    case FrameResult::NotLive: return "not-live";
    case FrameResult::MultipleFaces: return "multiple-faces";
    case FrameResult::Ok: return "ok";
    }
    return "";
}

Engine::Engine(const std::string &dir) {
    cv::setNumThreads(4);
    detector_ = cv::FaceDetectorYN::create(dir + "/face_detection_yunet_2023mar.onnx", "", {320, 320}, 0.8f, 0.3f, 50);
    recognizer_ = cv::FaceRecognizerSF::create(dir + "/face_recognition_sface_2021dec.onnx", "");
}

double illuminationGain(const cv::Mat &frame, const cv::Mat &previous, const cv::Rect &box) {
    if (previous.empty() || previous.size() != frame.size() || previous.type() != frame.type()) return 0;
    cv::Rect r = box & cv::Rect({0, 0}, frame.size());
    if (r.empty()) return 0;
    return cv::mean(frame(r))[0] - cv::mean(previous(r))[0];
}

FaceSample Engine::process(const cv::Mat &frame, const cv::Mat &previous, bool requireStrobe, bool single) {
    FaceSample s;
    double scale = std::min(1.0, 640.0 / std::max(frame.cols, frame.rows));
    cv::Mat img, small;
    cv::resize(frame, small, {}, scale, scale, cv::INTER_AREA);
    bool grey = small.channels() == 1;
    if (grey) cv::cvtColor(stretch(small, {{0, 0}, small.size()}), img, cv::COLOR_GRAY2BGR);
    else img = small;

    cv::Mat faces;
    detector_->setInputSize(img.size());
    detector_->detect(img, faces);
    if (faces.empty() || !faces.rows) return s;
    int best = 0, large = 0;
    auto area = [&](int i) { return faces.at<float>(i, 2) * faces.at<float>(i, 3); };
    for (int i = 0; i < faces.rows; i++) {
        if (faces.at<float>(i, 2) >= MIN_FACE) large++;
        if (area(i) > area(best)) best = i;
    }
    const float *f = faces.ptr<float>(best);
    cv::Rect box = cv::Rect(cv::Rect2f(f[0], f[1], f[2], f[3])) & cv::Rect({0, 0}, img.size());
    if (box.width < 4 || box.height < 4) return s;
    s.box = cv::Rect(int(box.x / scale), int(box.y / scale), int(box.width / scale), int(box.height / scale)) &
            cv::Rect({0, 0}, frame.size());
    if (f[2] < MIN_FACE) return s.result = FrameResult::TooFar, s;
    if (single && large > 1) return s.result = FrameResult::MultipleFaces, s;

    // Landmarks: right eye, left eye, nose tip, mouth corners.
    float eyeSpan = std::hypot(f[6] - f[4], f[7] - f[5]);
    float mid = (f[4] + f[6]) / 2;
    s.yaw = eyeSpan > 1 ? (f[8] - mid) / eyeSpan : 1;
    if (eyeSpan < 0.25f * f[2] || std::abs(s.yaw) > MAX_YAW) return s.result = FrameResult::NotFacing, s;
    if (requireStrobe && illuminationGain(frame, previous, s.box) < MIN_GAIN)
        return s.result = FrameResult::NotLive, s;

    if (grey) cv::cvtColor(stretch(small, box), img, cv::COLOR_GRAY2BGR);
    cv::Mat aligned, feature;
    recognizer_->alignCrop(img, faces.row(best), aligned);
    recognizer_->feature(aligned, feature);
    cv::normalize(feature.reshape(1, 1), feature);
    s.embedding.assign(feature.ptr<float>(0), feature.ptr<float>(0) + feature.total());
    s.result = FrameResult::Ok;
    return s;
}

double similarity(const Embedding &probe, const std::vector<Embedding> &enrolled) {
    std::vector<double> scores;
    for (auto &e : enrolled) {
        if (e.size() != probe.size()) continue;
        double dot = 0;
        for (size_t i = 0; i < e.size(); i++) dot += double(e[i]) * probe[i];
        scores.push_back(dot);
    }
    if (scores.empty()) return -1;
    size_t n = std::min<size_t>(3, scores.size());
    std::partial_sort(scores.begin(), scores.begin() + long(n), scores.end(), std::greater<>());
    double sum = 0;
    for (size_t i = 0; i < n; i++) sum += scores[i];
    return sum / double(n);
}
