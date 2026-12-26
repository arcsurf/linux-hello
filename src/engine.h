// Face detection, liveness and recognition.
#pragma once
#include <string>
#include <vector>

#include <opencv2/objdetect.hpp>

using Embedding = std::vector<float>;  // L2-normalised

enum class FrameResult { NoFace, TooFar, NotFacing, NotLive, MultipleFaces, Ok };
const char *hintName(FrameResult r);

struct FaceSample {
    FrameResult result = FrameResult::NoFace;
    cv::Rect box;
    float yaw = 0;    // -1..1, 0 = facing the camera
    Embedding embedding;
};

class Engine {
public:
    explicit Engine(const std::string &modelDir);
    // `previous` is the raw frame before `frame`; with requireStrobe the face
    // must be clearly brighter than in it, i.e. lit by the camera's emitter.
    FaceSample process(const cv::Mat &frame, const cv::Mat &previous, bool requireStrobe, bool single);
private:
    cv::Ptr<cv::FaceDetectorYN> detector_;
    cv::Ptr<cv::FaceRecognizerSF> recognizer_;
};

// Mean of the three best cosine similarities against the enrolled samples.
double similarity(const Embedding &probe, const std::vector<Embedding> &enrolled);

// How much brighter `box` is in `frame` than in `previous`, in grey levels.
double illuminationGain(const cv::Mat &frame, const cv::Mat &previous, const cv::Rect &box);
