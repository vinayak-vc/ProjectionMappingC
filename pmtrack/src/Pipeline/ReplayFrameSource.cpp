/**
 * @file ReplayFrameSource.cpp
 * @brief Session replay frame source.
 */
#include "PMTrack/Pipeline/ReplayFrameSource.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>

#include "PMTrack/Core/Log.h"

namespace pmt {

Result ReplayOptions::Parse(const std::string& spec, ReplayOptions* out) {
    ReplayOptions o;
    const size_t q = spec.find('?');
    o.dir = spec.substr(0, q);
    if (o.dir.empty())
        return Result::Fail("replay spec has no session folder");
    if (q != std::string::npos) {
        size_t pos = q + 1;
        while (pos < spec.size()) {
            size_t end = spec.find(',', pos);
            if (end == std::string::npos)
                end = spec.size();
            const std::string item = spec.substr(pos, end - pos);
            pos = end + 1;
            if (item.empty())
                continue;
            const size_t eq = item.find('=');
            const std::string key = item.substr(0, eq);
            const std::string val = eq == std::string::npos ? "" : item.substr(eq + 1);
            if (key == "fast" && val.empty())
                o.fast = true;
            else if (key == "loop" && val.empty())
                o.loop = true;
            else if (key == "speed") {
                char* e = nullptr;
                const double v = std::strtod(val.c_str(), &e);
                if (val.empty() || *e != '\0' || !(v >= 0.01 && v <= 100.0))
                    return Result::Fail("replay option speed must be a number in 0.01..100");
                o.speed = v;
            } else {
                return Result::Fail("unknown replay option '" + item + "'");
            }
        }
    }
    if (out != nullptr)
        *out = std::move(o);
    return Result::Ok();
}

ReplayFrameSource::ReplayFrameSource(ReplayOptions opt) : opt_(std::move(opt)) {}
ReplayFrameSource::~ReplayFrameSource() = default;

Result ReplayFrameSource::Open() {
    Result r = reader_.Open(opt_.dir);
    if (!r)
        return r;
    depthStream_ = reader_.FindFormat(PixelFormat::DepthU16Mm);
    irStream_ = reader_.FindStream("mono");
    if (irStream_ < 0 || reader_.streams()[static_cast<size_t>(irStream_)].format != PixelFormat::Gray8)
        irStream_ = reader_.FindFormat(PixelFormat::Gray8);
    if (depthStream_ < 0 && irStream_ < 0)
        return Result::Fail(opt_.dir + ": session has neither a depth nor a GRAY8 stream");
    const SessionStream& master =
        reader_.streams()[static_cast<size_t>(depthStream_ >= 0 ? depthStream_ : irStream_)];
    width_ = master.width;
    height_ = master.height;
    if (irStream_ >= 0 && depthStream_ >= 0) {
        const SessionStream& ir = reader_.streams()[static_cast<size_t>(irStream_)];
        if (ir.width != width_ || ir.height != height_) {
            if (log::Enabled(pmsdk::LogLevel::Warn))
                log::Warn("replay: IR stream size differs from depth, IR ignored");
            irStream_ = -1;
        }
    }
    // Pair depth and IR rows by sequence number (both strictly increasing).
    pairs_.clear();
    static const std::vector<FrameRecord> kNone;
    const auto& dr = depthStream_ >= 0 ? reader_.records(depthStream_) : kNone;
    const auto& ir = irStream_ >= 0 ? reader_.records(irStream_) : kNone;
    size_t i = 0, j = 0;
    while (i < dr.size() || j < ir.size()) {
        Pair p;
        if (j >= ir.size() || (i < dr.size() && dr[i].seq < ir[j].seq)) {
            p.depthRow = static_cast<int64_t>(i);
            p.deviceTsUs = dr[i].deviceTsUs;
            ++i;
        } else if (i >= dr.size() || ir[j].seq < dr[i].seq) {
            p.irRow = static_cast<int64_t>(j);
            p.deviceTsUs = ir[j].deviceTsUs;
            ++j;
        } else {
            p.depthRow = static_cast<int64_t>(i);
            p.irRow = static_cast<int64_t>(j);
            p.deviceTsUs = dr[i].deviceTsUs;
            ++i;
            ++j;
        }
        pairs_.push_back(p);
    }
    if (pairs_.empty())
        return Result::Fail(opt_.dir + ": session has no usable frames");
    std::lock_guard<std::mutex> lock(mutex_);
    closed_ = false;
    next_ = 0;
    seq_ = 0;
    crcErrors_ = 0;
    baseTsUs_ = pairs_.front().deviceTsUs;
    passOffsetUs_ = 0;
    startHostUs_ = SteadyNowUs();
    return Result::Ok();
}

void ReplayFrameSource::Close() noexcept {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
    }
    cv_.notify_all();
}

std::string ReplayFrameSource::Describe() const {
    return "replay " + opt_.dir + " (" + std::to_string(pairs_.size()) + " frames, " +
           std::to_string(width_) + "x" + std::to_string(height_) + ", " +
           (opt_.fast ? std::string("fast") : "x" + std::to_string(opt_.speed)) +
           (opt_.loop ? ", loop" : "") + ")";
}

bool ReplayFrameSource::Read(Frame& out) {
    Pair p;
    int64_t relUs = 0;
    int64_t dueHostUs = 0;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (closed_)
            return false;
        if (next_ >= pairs_.size()) {
            if (!opt_.loop)
                return false;
            // Next pass: continue the timeline after the last frame (+ one mean period).
            const int64_t span = pairs_.back().deviceTsUs - pairs_.front().deviceTsUs;
            // Divide in signed arithmetic: int64_t / size_t would convert the span to unsigned.
            passOffsetUs_ += span + std::max<int64_t>(1, span / static_cast<int64_t>(std::max<size_t>(1, pairs_.size() - 1)));
            next_ = 0;
        }
        p = pairs_[next_++];
        relUs = p.deviceTsUs - baseTsUs_ + passOffsetUs_;
        if (!opt_.fast) {
            dueHostUs = startHostUs_ + static_cast<int64_t>(static_cast<double>(relUs) / opt_.speed);
            const int64_t now = SteadyNowUs();
            if (now > dueHostUs + 200000) { // stalled consumer: do not burst, re-anchor the schedule
                startHostUs_ += now - dueHostUs;
                dueHostUs = now;
            }
            const int64_t waitUs = dueHostUs - now;
            if (waitUs > 0)
                cv_.wait_for(lock, std::chrono::microseconds(waitUs), [&] { return closed_; });
            if (closed_)
                return false;
        }
    }
    bool ok = true;
    out.hasDepth = out.hasIr = false;
    if (p.depthRow >= 0) {
        Result r = reader_.ReadFrame(depthStream_, static_cast<size_t>(p.depthRow), &scratch_, &ok);
        if (!r) {
            if (log::Enabled(pmsdk::LogLevel::Error))
                log::Error("replay: " + r.message);
            return false;
        }
        if (!ok) {
            ++crcErrors_;
            if (log::Enabled(pmsdk::LogLevel::Warn))
                log::Warn("replay: depth CRC mismatch at row " + std::to_string(p.depthRow));
        }
        // Payload is little-endian uint16 (spec section 4); this build targets little-endian hosts.
        std::memcpy(out.depthMm.data(), scratch_.data(), scratch_.size());
        out.hasDepth = true;
    }
    if (p.irRow >= 0) {
        Result r = reader_.ReadFrame(irStream_, static_cast<size_t>(p.irRow), &scratch_, &ok);
        if (!r) {
            if (log::Enabled(pmsdk::LogLevel::Error))
                log::Error("replay: " + r.message);
            return false;
        }
        if (!ok) {
            ++crcErrors_;
            if (log::Enabled(pmsdk::LogLevel::Warn))
                log::Warn("replay: IR CRC mismatch at row " + std::to_string(p.irRow));
        }
        std::memcpy(out.ir.data(), scratch_.data(), scratch_.size());
        out.hasIr = true;
    }
    out.seq = ++seq_;
    out.deviceTimestampUs = relUs;
    out.hostTimestampUs = opt_.fast ? SteadyNowUs() : dueHostUs;
    return true;
}

} // namespace pmt
