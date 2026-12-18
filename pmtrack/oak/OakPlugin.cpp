/**
 * @file OakPlugin.cpp
 * @brief PMTrackOak: the DepthAI v2.x device layer behind the C ABI in PMTrack/Device/OakPluginAbi.h.
 *
 * Pipeline (D-018): two mono cameras (CAM_B left with the IR flood, CAM_C right) at 1280x800 feed
 * StereoDepth (subpixel, depth aligned to the rectified left image = CAM_B). Two outputs:
 *   - "depth": uint16 millimetres, 0 = invalid;
 *   - "ir":    the rectified left image (uint8), geometrically aligned with depth, used by the glyph
 *              channel. (The raw mono stream is NOT aligned with depth.)
 * Exposure is fixed (anti-banding set), so the table readability does not breathe with the projection.
 *
 * MEASURED (OAK-D-PRO-W, USB 3, 2026-12-18): 1280x800 subpixel at 30 fps, 0 drops, with post-filters
 * off; with the DEFAULT preset's post-filters on it delivers 16 fps. Median filter and the L-R check do not
 * change the rate.
 *
 * STATUS: compiles against depthai-core v2.32.0 (win64 package, MSVC 14.44, 2026-12-18). Hardware
 * behaviour is verified with tools pmtrack_oak_smoke (see BT-24): preset DEFAULT may need tuning for
 * 30 fps at 1280x800, the host-synced timestamp clock is assumed to be std::chrono::steady_clock, and
 * IR intensity is 0..1 (v2.32 API; the mA variants are deprecated).
 *
 * Dual dot/flood alternation per frame is not implemented (plan §3.3: constant IR settings now;
 * alternation needs hardware tests, tracked on BT-24).
 */
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <string>

#include <depthai/depthai.hpp>

#include "PMTrack/Device/OakPluginAbi.h"

#if defined(_WIN32)
#define PMT_OAK_EXPORT extern "C" __declspec(dllexport)
#else
#define PMT_OAK_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace {

struct Device {
    std::unique_ptr<dai::Device> device;
    std::shared_ptr<dai::DataOutputQueue> depthQ, irQ;
    int32_t w = 0, h = 0;
    std::string lastError;
};

void CopyErr(const std::string& msg, char* err, int32_t cap) {
    if (err == nullptr || cap <= 0)
        return;
    std::snprintf(err, static_cast<size_t>(cap), "%s", msg.c_str());
}

int64_t ToUs(const std::chrono::time_point<std::chrono::steady_clock, std::chrono::nanoseconds>& t) {
    return std::chrono::duration_cast<std::chrono::microseconds>(t.time_since_epoch()).count();
}

} // namespace

PMT_OAK_EXPORT int32_t pmt_oak_abi_version(void) { return PMT_OAK_ABI_VERSION; }

PMT_OAK_EXPORT int32_t pmt_oak_open(const pmt_oak_open_t* cfg, void** handle, int32_t* w, int32_t* h,
                                    char* err, int32_t errCap) {
    if (cfg == nullptr || handle == nullptr || w == nullptr || h == nullptr ||
        cfg->structSize != static_cast<int32_t>(sizeof(pmt_oak_open_t))) {
        CopyErr("invalid open arguments", err, errCap);
        return 1;
    }
    auto dev = std::make_unique<Device>();
    try {
        dai::Pipeline pipeline;
        auto left = pipeline.create<dai::node::MonoCamera>();
        auto right = pipeline.create<dai::node::MonoCamera>();
        auto stereo = pipeline.create<dai::node::StereoDepth>();
        auto xDepth = pipeline.create<dai::node::XLinkOut>();
        auto xIr = pipeline.create<dai::node::XLinkOut>();
        xDepth->setStreamName("depth");
        xIr->setStreamName("ir");

        for (auto* cam : {left.get(), right.get()}) {
            cam->setResolution(dai::MonoCameraProperties::SensorResolution::THE_800_P);
            cam->setFps(static_cast<float>(cfg->fps));
            if (cfg->exposureUs > 0)
                cam->initialControl.setManualExposure(static_cast<uint32_t>(cfg->exposureUs),
                                                      static_cast<uint32_t>(cfg->iso));
            if (cfg->mainsHz == 50)
                cam->initialControl.setAntiBandingMode(dai::CameraControl::AntiBandingMode::MAINS_50_HZ);
            else if (cfg->mainsHz == 60)
                cam->initialControl.setAntiBandingMode(dai::CameraControl::AntiBandingMode::MAINS_60_HZ);
        }
        left->setBoardSocket(dai::CameraBoardSocket::CAM_B);
        right->setBoardSocket(dai::CameraBoardSocket::CAM_C);

        stereo->setDefaultProfilePreset(dai::node::StereoDepth::PresetMode::DEFAULT);
        stereo->setDepthAlign(dai::CameraBoardSocket::CAM_B);
        if (cfg->postFilters == 0) {
            // The DEFAULT preset enables spatial/temporal/speckle/decimation filters, which cap the stereo
            // node at ~16 fps at 1280x800 here (measured); without them it runs at the full 30 fps.
            // PMTrack filters depth itself (arm filter, height map), so they are off by default.
            dai::RawStereoDepthConfig sc = stereo->initialConfig.get();
            sc.postProcessing.spatialFilter.enable = false;
            sc.postProcessing.temporalFilter.enable = false;
            sc.postProcessing.speckleFilter.enable = false;
            sc.postProcessing.decimationFilter.decimationFactor = 1;
            stereo->initialConfig.set(sc);
        }
        stereo->setLeftRightCheck(cfg->lrCheck != 0);
        stereo->setSubpixel(true); // needed: whole-pixel depth steps are ~22 mm at 1.2 m
        stereo->initialConfig.setMedianFilter(cfg->median == 3   ? dai::MedianFilter::KERNEL_3x3
                                              : cfg->median == 5 ? dai::MedianFilter::KERNEL_5x5
                                              : cfg->median == 7 ? dai::MedianFilter::KERNEL_7x7
                                                                 : dai::MedianFilter::MEDIAN_OFF);
        left->out.link(stereo->left);
        right->out.link(stereo->right);
        stereo->depth.link(xDepth->input);
        stereo->rectifiedLeft.link(xIr->input);

        dev->device = std::make_unique<dai::Device>(pipeline);
        if (cfg->dotIntensity > 0.0f)
            dev->device->setIrLaserDotProjectorIntensity(cfg->dotIntensity);
        if (cfg->floodIntensity > 0.0f)
            dev->device->setIrFloodLightIntensity(cfg->floodIntensity);
        dev->depthQ = dev->device->getOutputQueue("depth", 4, false);
        dev->irQ = dev->device->getOutputQueue("ir", 4, false);
        dev->w = 1280;
        dev->h = 800;
    } catch (const std::exception& e) {
        CopyErr(std::string("OAK open failed: ") + e.what(), err, errCap);
        return 2;
    } catch (...) {
        CopyErr("OAK open failed: unknown error", err, errCap);
        return 2;
    }
    *w = dev->w;
    *h = dev->h;
    *handle = dev.release();
    return 0;
}

PMT_OAK_EXPORT int32_t pmt_oak_read(void* handle, uint16_t* depth, uint8_t* ir, int32_t* hasIr,
                                    int64_t* devTsUs, int64_t* hostTsUs, int64_t* seq,
                                    int32_t timeoutMs) {
    auto* d = static_cast<Device*>(handle);
    if (d == nullptr || depth == nullptr || ir == nullptr)
        return PMT_OAK_LOST;
    try {
        bool timedOut = false;
        std::shared_ptr<dai::ImgFrame> f =
            d->depthQ->get<dai::ImgFrame>(std::chrono::milliseconds(timeoutMs), timedOut);
        if (timedOut || f == nullptr)
            return PMT_OAK_TIMEOUT;
        const size_t pixels = static_cast<size_t>(d->w) * static_cast<size_t>(d->h);
        if (f->getWidth() != static_cast<unsigned>(d->w) || f->getHeight() != static_cast<unsigned>(d->h) ||
            f->getData().size() != pixels * sizeof(uint16_t)) {
            d->lastError = "unexpected depth frame size";
            return PMT_OAK_LOST;
        }
        std::memcpy(depth, f->getData().data(), pixels * sizeof(uint16_t));
        *devTsUs = ToUs(f->getTimestampDevice());
        *hostTsUs = ToUs(f->getTimestamp());
        *seq = static_cast<int64_t>(f->getSequenceNum());

        // The rectified-left frame of the same sequence number (produced by the same node).
        *hasIr = 0;
        for (int i = 0; i < 4; ++i) {
            std::shared_ptr<dai::ImgFrame> g = d->irQ->tryGet<dai::ImgFrame>();
            if (g == nullptr)
                break;
            if (static_cast<int64_t>(g->getSequenceNum()) == *seq && g->getData().size() == pixels) {
                std::memcpy(ir, g->getData().data(), pixels);
                *hasIr = 1;
                break;
            }
        }
        return PMT_OAK_FRAME;
    } catch (const std::exception& e) {
        d->lastError = e.what(); // XLink errors surface as exceptions when the device is unplugged
        return PMT_OAK_LOST;
    } catch (...) {
        d->lastError = "unknown error";
        return PMT_OAK_LOST;
    }
}

PMT_OAK_EXPORT const char* pmt_oak_last_error(void* handle) {
    auto* d = static_cast<Device*>(handle);
    return d != nullptr ? d->lastError.c_str() : "";
}

PMT_OAK_EXPORT void pmt_oak_close(void* handle) {
    auto* d = static_cast<Device*>(handle);
    if (d == nullptr)
        return;
    try {
        d->depthQ.reset();
        d->irQ.reset();
        d->device.reset(); // may throw if the device is already gone; ignore
    } catch (...) {
    }
    delete d;
}
