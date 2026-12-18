#include "PnmFileCamera.h"
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#include <algorithm>
#include <chrono>

namespace vision {

uint32_t PnmFileCamera::monotonicMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint32_t>(static_cast<uint64_t>(ts.tv_sec) * 1000u + static_cast<uint64_t>(ts.tv_nsec) / 1000000u);
}

namespace {
bool endsWith(const std::string& s, const char* tail) {
    const size_t n = std::char_traits<char>::length(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}
}  // namespace

bool PnmFileCamera::start(iFrameSink& sink) {
    stop();
    err_.clear();
    imgs_.clear();
    std::vector<std::string> files;
    struct stat st;
    if (stat(cfg_.path.c_str(), &st) != 0) {
        err_ = "no such file or folder: " + cfg_.path;
        return false;
    }
    if (S_ISDIR(st.st_mode)) {
        DIR* d = opendir(cfg_.path.c_str());
        if (d == nullptr) {
            err_ = "can't read " + cfg_.path;
            return false;
        }
        while (struct dirent* e = readdir(d)) {
            const std::string name = e->d_name;
            if (endsWith(name, ".pgm") || endsWith(name, ".ppm")) files.push_back(cfg_.path + "/" + name);
        }
        closedir(d);
        std::sort(files.begin(), files.end());
    } else {
        files.push_back(cfg_.path);
    }
    if (files.empty()) {
        err_ = "no .pgm or .ppm files in " + cfg_.path;
        return false;
    }
    for (const std::string& f : files) {
        PnmImage img;
        if (!img.load(f, &err_)) {
            imgs_.clear();
            return false;
        }
        imgs_.push_back(std::move(img));
    }
    if (cfg_.fps == 0) cfg_.fps = 1;
    stop_ = false;
    finished_ = false;
    frames_ = 0;
    thread_ = std::thread(&PnmFileCamera::run, this, &sink);
    return true;
}

void PnmFileCamera::run(iFrameSink* sink) {
    const auto period = std::chrono::microseconds(1000000u / cfg_.fps);
    auto       next = std::chrono::steady_clock::now();
    uint32_t   seq = 0;
    size_t     i = 0;
    while (!stop_) {
        const PnmImage& p = imgs_[i];
        GrayImage       g;
        g.data = p.px.data();
        g.width = p.width;
        g.height = p.height;
        g.stride = p.width;
        sink->onFrame(g, seq++, cfg_.nowMs ? cfg_.nowMs() : monotonicMs());
        ++frames_;
        if (++i == imgs_.size()) {
            if (!cfg_.loop) break;
            i = 0;
        }
        next += period;
        std::this_thread::sleep_until(next);
    }
    finished_ = true;
}

void PnmFileCamera::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

CameraStats PnmFileCamera::stats() const {
    CameraStats s;
    s.frames = frames_.load();
    return s;
}

}  // namespace vision
