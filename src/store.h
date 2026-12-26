// Enrolled face templates, one root-only file per user.
#pragma once
#include <string>
#include <vector>

#include "engine.h"

struct FaceTemplate {
    int id = 0;
    long created = 0;
    std::string camera;  // CameraInfo::id used to enrol
    std::string label;
    std::vector<Embedding> samples;
};

class Store {
public:
    explicit Store(std::string dir) : dir_(std::move(dir)) {}
    // Returns an empty list when the file is missing or belongs to another user.
    std::vector<FaceTemplate> load(unsigned uid, const std::string &user) const;
    bool save(unsigned uid, const std::string &user, const std::vector<FaceTemplate> &faces) const;
private:
    std::string dir_;
};
