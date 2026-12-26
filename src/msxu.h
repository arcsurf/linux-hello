// Microsoft UVC extension unit (MSXU) controls for infrared cameras.
// Reference: "Microsoft extensions to USB Video Class 1.5 specification".
#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Finds the MSXU unit in raw USB descriptors, restricted to one VideoControl
// interface. Returns the unit id, or -1. `controls` receives bmControls.
int findMsxu(const std::vector<uint8_t> &descriptors, int controlInterface, uint32_t &controls);

// Builds the SET_CUR payload enabling face authentication from a GET_MAX
// payload. Returns false when no streaming interface supports it.
// `alternating` is set when D1 (alternating illumination) is selected.
bool buildFaceAuthPayload(const std::vector<uint8_t> &max, std::vector<uint8_t> &out, bool &alternating);

// Switches the IR emitter on for the lifetime of the object and restores the
// previous value afterwards.
class IrEmitter {
public:
    IrEmitter(int fd, const std::string &sysfsDevice, const std::string &customControl);
    ~IrEmitter();
    IrEmitter(const IrEmitter &) = delete;
    IrEmitter &operator=(const IrEmitter &) = delete;
    bool active() const { return active_; }
    bool alternating() const { return alternating_; }
private:
    bool query(uint8_t selector, uint8_t request, std::vector<uint8_t> &data);
    bool apply(uint8_t selector, std::vector<uint8_t> value);
    int fd_;
    uint8_t unit_ = 0, selector_ = 0;
    std::vector<uint8_t> previous_;
    bool active_ = false, alternating_ = false;
};

bool hasFaceAuthControl(const std::string &sysfsDevice);
