/**
 * @file Protocol.cpp
 * @brief OSC protocol v1 builders and parsers.
 */
#include "Protocol.h"

#include <cmath>
#include <cstring>

namespace pmt::service::proto {

using osc::Arg;
using osc::Message;

Message MakeHello(const std::string& v, const std::string& rigId) {
    return {kHello, {Arg::Str(v), Arg::Int(kProtocolVersion), Arg::Str(rigId)}};
}

Message MakeFrame(int64_t seq, int64_t ts, int32_t n) {
    return {kFrame, {Arg::Long(seq), Arg::Long(ts), Arg::Int(n)}};
}

Message MakeObj(const pmt_object_t& o) {
    // typeId is NUL-terminated inside its array (C API contract); bound it anyway.
    const size_t len = strnlen(o.typeId, sizeof o.typeId);
    return {kObj,
            {Arg::Int(o.trackId), Arg::Str(std::string(o.typeId, len)), Arg::Int(o.instanceId), Arg::Int(o.team),
             Arg::Int(static_cast<int32_t>(o.cls)), Arg::Int(static_cast<int32_t>(o.state)), Arg::Float(o.x_mm),
             Arg::Float(o.y_mm), Arg::Float(o.theta_deg), Arg::Float(o.vx_mm_s), Arg::Float(o.vy_mm_s),
             Arg::Float(o.confidence)}};
}

Message MakeStats(const StatsReport& r) {
    return {kStats,
            {Arg::Long(r.seq), Arg::Long(r.deviceTimestampUs), Arg::Float(r.perceptionP50Ms), Arg::Float(r.latencyP50Ms),
             Arg::Float(r.depthFps), Arg::Float(r.irFps), Arg::Int(r.droppedFrames), Arg::Int(r.deviceState)}};
}

Message MakeHealth(float driftMm, bool flagged) { return {kHealth, {Arg::Float(driftMm), Arg::Int(flagged ? 1 : 0)}}; }
Message MakeStatus(int32_t flags) { return {kStatus, {Arg::Int(flags)}}; }
Message MakeCmd(const std::string& cmd) { return {kCmd, {Arg::Str(cmd)}}; }

std::vector<std::vector<uint8_t>> BuildSnapshotBundles(int64_t seq, int64_t ts, const pmt_object_t* objs,
                                                       int32_t count, size_t maxSize) {
    std::vector<std::vector<uint8_t>> out;
    const Message frame = MakeFrame(seq, ts, count);
    osc::BundleBuilder b(osc::kTimeTagImmediately, maxSize);
    b.Add(frame);
    int inBundle = 0;
    for (int32_t i = 0; i < count; ++i) {
        const Message m = MakeObj(objs[i]);
        if (!b.Add(m)) {
            if (inBundle == 0)
                continue; // an object that cannot fit even alone (impossible with typeId <= 31 chars): skip it
            out.push_back(b.data());
            b.Reset();
            b.Add(frame);
            inBundle = 0;
            if (!b.Add(m))
                continue;
        }
        ++inBundle;
    }
    out.push_back(b.data());
    return out;
}

std::vector<std::vector<uint8_t>> BuildOutlineBundles(int32_t trackId, int32_t version, const std::vector<float>& xy,
                                                      size_t maxSize) {
    std::vector<std::vector<uint8_t>> out;
    const int n = static_cast<int>(xy.size() / 2);
    if (xy.size() % 2 != 0 || n < 3 || n > kOutlineMaxPoints)
        return out;
    osc::BundleBuilder b(osc::kTimeTagImmediately, maxSize);
    for (int first = 0; first < n; first += kOutlinePointsPerMessage) {
        Message m{kOutline, {Arg::Int(trackId), Arg::Int(version), Arg::Int(first), Arg::Int(n)}};
        for (int k = first; k < n && k < first + kOutlinePointsPerMessage; ++k) {
            m.args.push_back(Arg::Float(xy[static_cast<size_t>(2 * k)]));
            m.args.push_back(Arg::Float(xy[static_cast<size_t>(2 * k + 1)]));
        }
        if (!b.Add(m)) {
            if (b.count() == 0)
                return {}; // cannot fit even alone (tiny maxSize)
            out.push_back(b.data());
            b.Reset();
            if (!b.Add(m))
                return {};
        }
    }
    out.push_back(b.data());
    return out;
}

namespace {
bool Is(const Message& m, const char* addr, const char* tags) { return m.address == addr && m.Tags() == tags; }
} // namespace

bool ParseOutline(const Message& m, int32_t* trackId, int32_t* version, int32_t* firstPoint, int32_t* totalPoints,
                  std::vector<float>* xy) {
    if (m.address != kOutline || m.args.size() < 6 || m.args.size() > 4 + 2 * kOutlinePointsPerMessage ||
        m.args.size() % 2 != 0)
        return false;
    const std::string tags = m.Tags();
    if (tags.compare(0, 4, "iiii") != 0 || tags.find_first_not_of('f', 4) != std::string::npos)
        return false;
    const int32_t first = m.args[2].i, total = m.args[3].i;
    const int32_t count = static_cast<int32_t>((m.args.size() - 4) / 2);
    if (total < 3 || total > kOutlineMaxPoints || first < 0 || first + count > total)
        return false;
    for (size_t i = 4; i < m.args.size(); ++i)
        if (!std::isfinite(m.args[i].f))
            return false;
    *trackId = m.args[0].i;
    *version = m.args[1].i;
    *firstPoint = first;
    *totalPoints = total;
    for (size_t i = 4; i < m.args.size(); ++i)
        xy->push_back(m.args[i].f);
    return true;
}

bool ParseFrame(const Message& m, int64_t* seq, int64_t* ts, int32_t* count) {
    if (!Is(m, kFrame, "hhi"))
        return false;
    *seq = m.args[0].h;
    *ts = m.args[1].h;
    *count = m.args[2].i;
    return true;
}

bool ParseObj(const Message& m, pmt_object_t* o) {
    if (!Is(m, kObj, "isiiiiffffff") || m.args[1].s.size() >= PMT_MAX_TYPE_ID)
        return false;
    std::memset(o, 0, sizeof *o);
    o->trackId = m.args[0].i;
    std::memcpy(o->typeId, m.args[1].s.data(), m.args[1].s.size());
    o->instanceId = m.args[2].i;
    o->team = m.args[3].i;
    o->cls = static_cast<pmt_class_t>(m.args[4].i);
    o->state = static_cast<pmt_state_t>(m.args[5].i);
    o->x_mm = m.args[6].f;
    o->y_mm = m.args[7].f;
    o->theta_deg = m.args[8].f;
    o->vx_mm_s = m.args[9].f;
    o->vy_mm_s = m.args[10].f;
    o->confidence = m.args[11].f;
    return true;
}

bool ParseStats(const Message& m, pmt_stats_t* s) {
    if (!Is(m, kStats, "hhffffii"))
        return false;
    std::memset(s, 0, sizeof *s);
    s->seq = m.args[0].h;
    s->deviceTimestampUs = m.args[1].h;
    s->perceptionMs = m.args[2].f;
    s->latencyMs = m.args[3].f;
    s->depthFps = m.args[4].f;
    s->irFps = m.args[5].f;
    s->droppedFrames = m.args[6].i;
    s->deviceState = m.args[7].i;
    return true;
}

bool ParseHello(const Message& m, std::string* v, int32_t* p, std::string* rig) {
    if (!Is(m, kHello, "sis"))
        return false;
    *v = m.args[0].s;
    *p = m.args[1].i;
    *rig = m.args[2].s;
    return true;
}

bool ParseHealth(const Message& m, float* d, int32_t* f) {
    if (!Is(m, kHealth, "fi"))
        return false;
    *d = m.args[0].f;
    *f = m.args[1].i;
    return true;
}

bool ParseStatus(const Message& m, int32_t* flags) {
    if (!Is(m, kStatus, "i"))
        return false;
    *flags = m.args[0].i;
    return true;
}

bool ParseCmd(const Message& m, std::string* cmd) {
    if (!Is(m, kCmd, "s"))
        return false;
    *cmd = m.args[0].s;
    return true;
}

} // namespace pmt::service::proto
