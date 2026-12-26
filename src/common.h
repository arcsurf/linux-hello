// Shared helpers: configuration, socket line protocol, logging.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#ifndef LH_SOCKET
#define LH_SOCKET "/run/linux-hello/socket"
#endif
#ifndef LH_CONFIG
#define LH_CONFIG "/etc/linux-hello/config.ini"
#endif
#ifndef LH_STATE_DIR
#define LH_STATE_DIR "/var/lib/linux-hello"
#endif
#ifndef LH_MODEL_DIR
#define LH_MODEL_DIR "/usr/share/linux-hello/models"
#endif

struct Config {
    std::string device = "auto";  // "auto" or a /dev/videoN path
    bool allowRgb = false;        // accept ordinary colour cameras (weak)
    bool liveness = true;         // require the IR emitter to light the face
    double thresholdIr = 0.50;    // cosine similarity
    double thresholdRgb = 0.45;
    int timeout = 5;              // seconds per attempt
    int minMatches = 2;           // consecutive matching frames
    int maxFailures = 5;          // rejected attempts before lockout
    int lockoutSeconds = 60;
    std::string irControl;        // "unit:selector:hexbytes" for non-standard cameras

    static Config load(const std::string &path = LH_CONFIG);
};

void logLine(const char *level, const std::string &msg);  // stderr, picked up by the journal

std::string trim(const std::string &s);
std::vector<std::string> split(const std::string &s);  // on whitespace
std::string base64(const uint8_t *data, size_t len);
bool unbase64(const std::string &in, std::vector<uint8_t> &out);
bool unhex(const std::string &in, std::vector<uint8_t> &out);
bool validUserName(const std::string &s);
std::string readSmallFile(const std::string &path);  // trimmed, "" on error
bool isSpanish();  // from LC_ALL / LC_MESSAGES / LANG
inline const char *tr(const char *en, const char *es) { return isSpanish() ? es : en; }

// Newline-delimited messages over a stream socket.
class LineSocket {
public:
    explicit LineSocket(int fd) : fd_(fd) {}
    ~LineSocket();
    LineSocket(const LineSocket &) = delete;
    LineSocket &operator=(const LineSocket &) = delete;
    bool send(const std::string &line);
    bool recv(std::string &line, int timeoutMs, size_t maxLen);
    bool peerClosed() const;
    int fd() const { return fd_; }
    static int connectTo(const std::string &path);  // -1 on error
private:
    int fd_;
    std::string buf_;
};
