#include "LibcameraCamera.h"
#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <algorithm>
#include <libcamera/libcamera.h>

namespace vision {

using namespace libcamera;

namespace {
// The formats whose plane 0 is 8-bit Y, one byte a pixel.
bool lumaFirst(const PixelFormat& f) {
    return f == formats::YUV420 || f == formats::YVU420 || f == formats::NV12 || f == formats::NV21 ||
           f == formats::YUV422 || f == formats::NV16 || f == formats::NV61;
}

void dmaSync(int fd, uint64_t flags) {
    if (fd < 0) return;
    struct dma_buf_sync s;
    s.flags = flags;
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &s);   // not every buffer supports it; harmless then
}
}  // namespace

uint32_t LibcameraCamera::nowMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint32_t>(static_cast<uint64_t>(ts.tv_sec) * 1000u + static_cast<uint64_t>(ts.tv_nsec) / 1000000u);
}

LibcameraCamera::LibcameraCamera(const Config& cfg) : cfg_(cfg) {}

LibcameraCamera::~LibcameraCamera() { stop(); }

std::vector<std::string> LibcameraCamera::list() {
    std::vector<std::string> ids;
    CameraManager            cm;
    if (cm.start() != 0) return ids;
    for (const std::shared_ptr<Camera>& c : cm.cameras()) ids.push_back(c->id());
    cm.stop();
    return ids;
}

void LibcameraCamera::fail(const std::string& why) {
    err_ = why;
    stop();
}

bool LibcameraCamera::start(iFrameSink& sink) {
    stop();
    err_.clear();
    sink_ = &sink;

    cm_ = std::make_unique<CameraManager>();
    if (cm_->start() != 0) {
        cm_.reset();
        err_ = "libcamera's camera manager didn't start";
        return false;
    }
    if (cfg_.cameraId.empty()) {
        if (!cm_->cameras().empty()) camera_ = cm_->cameras().front();
    } else {
        camera_ = cm_->get(cfg_.cameraId);
    }
    if (!camera_) {
        fail(cfg_.cameraId.empty() ? "no camera found" : "no camera " + cfg_.cameraId);
        return false;
    }
    name_ = camera_->id();
    if (camera_->acquire() != 0) {
        fail("camera in use by another program: " + name_);
        return false;
    }
    acquired_ = true;

    std::unique_ptr<CameraConfiguration> config = camera_->generateConfiguration({StreamRole::VideoRecording});
    if (!config || config->size() != 1) {
        fail("the camera offers no video stream");
        return false;
    }
    StreamConfiguration& sc = config->at(0);
    sc.pixelFormat = formats::YUV420;
    sc.size = Size(cfg_.width, cfg_.height);
    sc.bufferCount = cfg_.buffers ? cfg_.buffers : 4;
    if (config->validate() == CameraConfiguration::Invalid) {
        fail("the camera refused the configuration");
        return false;
    }
    if (!lumaFirst(sc.pixelFormat)) {   // validate() may have picked another format
        fail("the camera offers " + sc.pixelFormat.toString() + ", not a YUV format with Y first");
        return false;
    }
    if (sc.size.width > 0xFFFF || sc.size.height > 0xFFFF) {
        fail("frame too large");
        return false;
    }
    if (camera_->configure(config.get()) != 0) {
        fail("configure() failed");
        return false;
    }
    stream_ = sc.stream();
    w_ = static_cast<uint16_t>(sc.size.width);
    h_ = static_cast<uint16_t>(sc.size.height);
    stride_ = sc.stride;
    fmt_ = sc.pixelFormat.toString();

    alloc_ = std::make_unique<FrameBufferAllocator>(camera_);
    if (alloc_->allocate(stream_) < 0) {
        fail("couldn't allocate buffers");
        return false;
    }
    for (const std::unique_ptr<FrameBuffer>& buf : alloc_->buffers(stream_)) {
        // Map the whole dmabuf the planes live in; Y is plane 0.
        const FrameBuffer::Plane& y = buf->planes()[0];
        size_t                    len = 0;
        for (const FrameBuffer::Plane& p : buf->planes())
            if (p.fd.get() == y.fd.get()) len = std::max<size_t>(len, p.offset + p.length);
        void* base = mmap(nullptr, len, PROT_READ, MAP_SHARED, y.fd.get(), 0);
        if (base == MAP_FAILED) {
            fail("couldn't map a frame buffer");
            return false;
        }
        Mapping m;
        m.base = static_cast<uint8_t*>(base);
        m.len = len;
        m.fd = y.fd.get();
        m.yOffset = y.offset;
        maps_.push_back(m);
        if (static_cast<size_t>(stride_) * h_ > y.length) {
            fail("plane 0 is smaller than stride x height");
            return false;
        }

        std::unique_ptr<Request> req = camera_->createRequest(maps_.size() - 1);   // cookie: the mapping
        if (!req || req->addBuffer(stream_, buf.get()) != 0) {
            fail("couldn't make a request");
            return false;
        }
        requests_.push_back(std::move(req));
    }

    ControlList ctrls(controls::controls);
    if (cfg_.fps > 0) {
        const int64_t frameUs = 1000000 / cfg_.fps;
        ctrls.set(controls::FrameDurationLimits, {frameUs, frameUs});
    }
    if (cfg_.exposureUs > 0) {
#if LIBCAMERA_VERSION_MAJOR > 0 || LIBCAMERA_VERSION_MINOR >= 5
        ctrls.set(controls::ExposureTimeMode, controls::ExposureTimeModeManual);
#else
        ctrls.set(controls::AeEnable, false);
#endif
        ctrls.set(controls::ExposureTime, static_cast<int32_t>(cfg_.exposureUs));
    }
    if (cfg_.gain > 0) {
#if LIBCAMERA_VERSION_MAJOR > 0 || LIBCAMERA_VERSION_MINOR >= 5
        ctrls.set(controls::AnalogueGainMode, controls::AnalogueGainModeManual);
#endif
        ctrls.set(controls::AnalogueGain, cfg_.gain);
    }

    camera_->requestCompleted.connect(this, &LibcameraCamera::onRequest);
    running_ = true;
    seq_ = 0;
    if (camera_->start(&ctrls) != 0) {
        running_ = false;
        fail("the camera didn't start");
        return false;
    }
    started_ = true;
    for (std::unique_ptr<Request>& r : requests_) {
        if (camera_->queueRequest(r.get()) != 0) {
            fail("couldn't queue a request");
            return false;
        }
    }
    return true;
}

void LibcameraCamera::onRequest(Request* r) {
    if (r->status() == Request::RequestCancelled || !running_) return;
    const size_t idx = static_cast<size_t>(r->cookie());
    FrameBuffer* fb = r->findBuffer(stream_);
    if (fb == nullptr || idx >= maps_.size() || fb->metadata().status != FrameMetadata::FrameSuccess) {
        ++errors_;
    } else {
        const uint32_t now = nowMs();
        uint32_t       t = now;
        const auto     ts = r->metadata().get(controls::SensorTimestamp);
        if (ts) {
            const uint32_t stamp = static_cast<uint32_t>(static_cast<uint64_t>(*ts) / 1000000u);
            const int32_t  off = static_cast<int32_t>(now - stamp);
            if (off >= -2000 && off <= 2000)
                t = stamp;
            else
                ++clockMismatches_;
        }
        const Mapping& m = maps_[idx];
        GrayImage      g;
        g.data = m.base + m.yOffset;
        g.width = w_;
        g.height = h_;
        g.stride = stride_;
        dmaSync(m.fd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
        sink_->onFrame(g, seq_++, t);
        dmaSync(m.fd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ);
        ++frames_;
    }
    if (!running_) return;
    r->reuse(Request::ReuseBuffers);
    if (camera_->queueRequest(r) != 0) ++errors_;
}

void LibcameraCamera::stop() {
    running_ = false;
    if (camera_) {
        if (started_) camera_->stop();   // cancels what's queued; no callbacks after it returns
        started_ = false;
        camera_->requestCompleted.disconnect(this);
    }
    requests_.clear();
    for (Mapping& m : maps_)
        if (m.base) munmap(m.base, m.len);
    maps_.clear();
    alloc_.reset();
    if (camera_) {
        if (acquired_) camera_->release();
        acquired_ = false;
        camera_.reset();
    }
    if (cm_) {
        cm_->stop();
        cm_.reset();
    }
    stream_ = nullptr;
}

CameraStats LibcameraCamera::stats() const {
    CameraStats s;
    s.frames = frames_.load();
    s.errors = errors_.load();
    return s;
}

}  // namespace vision
