/**
 * @file SyntheticFrameSource.cpp
 * @brief Deterministic synthetic depth/IR generator.
 */
#include "PMTrack/Pipeline/SyntheticFrameSource.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>

namespace pmt {

Result SyntheticOptions::Parse(const std::string& spec, SyntheticOptions* out) {
    static const std::string kPrefix = "synthetic:";
    if (spec.compare(0, kPrefix.size(), kPrefix) != 0)
        return Result::Fail("not a synthetic source spec: " + spec);
    SyntheticOptions o;
    size_t pos = kPrefix.size();
    while (pos < spec.size()) {
        size_t end = spec.find(',', pos);
        if (end == std::string::npos)
            end = spec.size();
        const std::string item = spec.substr(pos, end - pos);
        pos = end + 1;
        if (item.empty())
            continue;
        const size_t eq = item.find('=');
        if (eq == std::string::npos)
            return Result::Fail("synthetic option '" + item + "' must be key=value");
        const std::string key = item.substr(0, eq), val = item.substr(eq + 1);
        char* endp = nullptr;
        const double v = std::strtod(val.c_str(), &endp);
        if (val.empty() || endp == nullptr || *endp != '\0' || !std::isfinite(v))
            return Result::Fail("synthetic option '" + key + "' has a bad value");
        if (key == "fps")
            o.fps = v;
        else if (key == "w")
            o.width = static_cast<int32_t>(v);
        else if (key == "h")
            o.height = static_cast<int32_t>(v);
        else if (key == "depthEvery")
            o.depthEvery = static_cast<int32_t>(v);
        else if (key == "irEvery")
            o.irEvery = static_cast<int32_t>(v);
        else
            return Result::Fail("unknown synthetic option '" + key + "'");
    }
    if (o.fps < 1.0 || o.fps > 1000.0)
        return Result::Fail("synthetic fps must be in 1..1000");
    if (o.width < 8 || o.width > 1920 || o.height < 8 || o.height > 1200)
        return Result::Fail("synthetic size must be within 8x8..1920x1200");
    if (o.depthEvery < 1 || o.irEvery < 1)
        return Result::Fail("synthetic depthEvery/irEvery must be >= 1");
    if (out != nullptr)
        *out = o;
    return Result::Ok();
}

Result SyntheticFrameSource::Open() {
    std::lock_guard<std::mutex> lock(mutex_);
    closed_ = false;
    seq_ = 0;
    periodUs_ = static_cast<int64_t>(1e6 / opt_.fps);
    startHostUs_ = SteadyNowUs();
    return Result::Ok();
}

void SyntheticFrameSource::Close() noexcept {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
    }
    cv_.notify_all();
}

std::string SyntheticFrameSource::Describe() const {
    return "synthetic " + std::to_string(opt_.width) + "x" + std::to_string(opt_.height) + " @ " +
           std::to_string(static_cast<int>(opt_.fps)) + " fps";
}

bool SyntheticFrameSource::Read(Frame& out) {
    int64_t seq = 0, dueHostUs = 0;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (closed_)
            return false;
        seq = ++seq_;
        dueHostUs = startHostUs_ + seq * periodUs_;
        const int64_t now = SteadyNowUs();
        if (now > dueHostUs + 2 * periodUs_) {
            // Fell behind (stalled consumer or machine): restart the schedule instead of bursting.
            startHostUs_ = now - seq * periodUs_;
            dueHostUs = now;
        }
        const int64_t waitUs = dueHostUs - now;
        if (waitUs > 0) {
            cv_.wait_for(lock, std::chrono::microseconds(waitUs), [&] { return closed_; });
        }
        if (closed_)
            return false;
    }

    out.seq = seq;
    out.deviceTimestampUs = seq * periodUs_;
    out.hostTimestampUs = dueHostUs;
    out.hasDepth = (seq % opt_.depthEvery) == 0;
    out.hasIr = (seq % opt_.irEvery) == 0;
    const int32_t w = out.width, h = out.height;

    // Three boxes on fixed Lissajous-like paths (pixel space), heights 30/45/60 mm.
    struct Box {
        double cx, cy, hw, hh;
        uint16_t heightMm;
    };
    Box boxes[3];
    const double t = static_cast<double>(seq) * 0.02;
    for (int i = 0; i < 3; ++i) {
        const double ph = i * 2.1;
        boxes[i] = {w * (0.5 + 0.3 * std::sin(t + ph)), h * (0.5 + 0.3 * std::cos(0.7 * t + ph)),
                    w * 0.06, h * 0.08, static_cast<uint16_t>(30 + 15 * i)};
    }

    for (int32_t y = 0; y < h; ++y) {
        for (int32_t x = 0; x < w; ++x) {
            uint16_t depth = kTableDepthMm;
            uint8_t ir = static_cast<uint8_t>(40 + (x * 60) / w); // lit table gradient
            for (const Box& b : boxes) {
                if (std::fabs(x - b.cx) <= b.hw && std::fabs(y - b.cy) <= b.hh) {
                    depth = static_cast<uint16_t>(kTableDepthMm - b.heightMm);
                    ir = static_cast<uint8_t>(200 + b.heightMm / 4);
                }
            }
            // Deterministic +-1 mm "sensor noise" from a hash of position and frame.
            const uint32_t hsh = static_cast<uint32_t>(x * 73856093) ^
                                 static_cast<uint32_t>(y * 19349663) ^
                                 static_cast<uint32_t>(seq * 83492791);
            const int noise = static_cast<int>(hsh % 3) - 1;
            const size_t idx =
                static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
            out.depthMm[idx] = static_cast<uint16_t>(depth + noise);
            out.ir[idx] = ir;
        }
    }
    return true;
}

} // namespace pmt
