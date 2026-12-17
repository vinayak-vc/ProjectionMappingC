// Synthetic scenario builder (M2-14), see Scenario.h.
#include "Scenario.h"

#include <algorithm>
#include <cmath>
#include <gtest/gtest.h>

#include "PMTrack/Record/Session.h"

namespace pmt_test {

namespace {
struct Init {
    static void Build(World* w) {
        pmt::Result r = pmt::RigContext::Load(w->rigPath(), &w->rig);
        EXPECT_TRUE(r) << r.message;
        r = pmt::Catalog::LoadDir(w->catalogPath(), &w->catalog);
        EXPECT_TRUE(r) << r.message;
        w->depth = std::make_unique<DepthRenderer>(w->rig->frame);
        w->ir = std::make_unique<IrRenderer>(w->rig->frame);
    }
};
} // namespace

World& World::Get() {
    static World* w = [] {
        auto* p = new World(); // leaked on purpose: lives for the whole test binary
        Init::Build(p);
        return p;
    }();
    return *w;
}

std::string World::rigPath() const { return std::string(PMTRACK_TEST_DATA_DIR) + "/rigs/sim-pooltable-8ft.json"; }
std::string World::catalogPath() const { return std::string(PMTRACK_TEST_DATA_DIR) + "/catalog_v1"; }

int Scenario::AddCard(int glyphId, double x, double y, double thetaDeg) {
    SceneObject o;
    o.kind = Kind::Card;
    o.glyphId = glyphId;
    const pmt::GlyphEntry* g = w_.catalog.FindGlyph(glyphId);
    if (g != nullptr) {
        o.typeId = g->typeId;
        o.instance = g->instance;
        o.team = g->team;
    } else {
        o.typeId = "unknown";
    }
    o.path.push_back({0.0, x, y, thetaDeg});
    objs_.push_back(std::move(o));
    return static_cast<int>(objs_.size()) - 1;
}

int Scenario::AddBook(double x, double y, double thetaDeg, double lenX, double lenY, double h) {
    SceneObject o;
    o.kind = Kind::Book;
    o.typeId = "book.generic";
    o.lenX = lenX;
    o.lenY = lenY;
    o.height = h;
    o.path.push_back({0.0, x, y, thetaDeg});
    objs_.push_back(std::move(o));
    return static_cast<int>(objs_.size()) - 1;
}

int Scenario::AddArm(double x, double y, double thetaDeg, double lenX, double lenY, double h) {
    SceneObject o;
    o.kind = Kind::Arm;
    o.typeId = "arm";
    o.lenX = lenX;
    o.lenY = lenY;
    o.height = h;
    o.path.push_back({0.0, x, y, thetaDeg});
    objs_.push_back(std::move(o));
    return static_cast<int>(objs_.size()) - 1;
}

Scenario& Scenario::MoveTo(int i, double t0, double t1, double x, double y, double thetaDeg) {
    SceneObject& o = obj(i);
    const Keyframe last = o.path.back();
    if (t0 > last.t)
        o.path.push_back({t0, last.x, last.y, last.thetaDeg}); // hold until t0
    o.path.push_back({t1, x, y, thetaDeg});
    return *this;
}

Scenario& Scenario::Visible(int i, double from, double to) {
    obj(i).visibleFrom = from;
    obj(i).visibleTo = to;
    return *this;
}

namespace {
Keyframe PoseAt(const SceneObject& o, double t) {
    const auto& p = o.path;
    if (t <= p.front().t)
        return p.front();
    if (t >= p.back().t)
        return p.back();
    for (size_t k = 1; k < p.size(); ++k) {
        if (t <= p[k].t) {
            const double a = (t - p[k - 1].t) / std::max(1e-9, p[k].t - p[k - 1].t);
            return {t, p[k - 1].x + a * (p[k].x - p[k - 1].x), p[k - 1].y + a * (p[k].y - p[k - 1].y),
                    p[k - 1].thetaDeg + a * (p[k].thetaDeg - p[k - 1].thetaDeg)};
        }
    }
    return p.back();
}

bool InsideBox(const SceneObject& b, const Keyframe& pose, double x, double y) {
    const double th = pose.thetaDeg * 3.14159265358979323846 / 180.0;
    const double dx = x - pose.x, dy = y - pose.y;
    const double lx = std::cos(th) * dx + std::sin(th) * dy, ly = -std::sin(th) * dx + std::cos(th) * dy;
    return std::fabs(lx) <= b.lenX / 2 && std::fabs(ly) <= b.lenY / 2;
}
} // namespace

std::vector<TruthObject> Scenario::Truth(int idx) const {
    const double t = idx / opt_.fps;
    std::vector<TruthObject> out;
    for (size_t i = 0; i < objs_.size(); ++i) {
        const SceneObject& o = objs_[i];
        TruthObject tr;
        tr.index = static_cast<int>(i);
        tr.kind = o.kind;
        tr.typeId = o.typeId;
        tr.glyphId = o.glyphId;
        tr.instance = o.instance;
        tr.team = o.team;
        const Keyframe p = PoseAt(o, t);
        tr.x = p.x;
        tr.y = p.y;
        tr.thetaDeg = p.thetaDeg;
        tr.visible = t >= o.visibleFrom && t < o.visibleTo;
        out.push_back(tr);
    }
    // Card heights: resting on the highest visible book under the card centre.
    for (TruthObject& c : out) {
        if (c.kind != Kind::Card)
            continue;
        for (size_t j = 0; j < objs_.size(); ++j)
            if (objs_[j].kind == Kind::Book && out[j].visible &&
                InsideBox(objs_[j], {t, out[j].x, out[j].y, out[j].thetaDeg}, c.x, c.y))
                c.z = std::max(c.z, objs_[j].height);
    }
    return out;
}

void Scenario::RenderFrame(int idx, pmt::Frame* f, bool depth, bool ir) const {
    const int w = w_.depth->width(), h = w_.depth->height();
    if (f->width != w || f->height != h)
        f->Allocate(w, h);
    f->deviceTimestampUs = TimestampUs(idx);
    f->hostTimestampUs = f->deviceTimestampUs;
    f->seq = idx + 1;
    f->hasDepth = depth;
    f->hasIr = ir;
    const std::vector<TruthObject> truth = Truth(idx);
    const uint32_t seed = opt_.seed * 100003u + static_cast<uint32_t>(idx);
    if (depth) {
        std::vector<SceneBox> boxes;
        for (const TruthObject& t : truth) {
            const SceneObject& o = objs_[static_cast<size_t>(t.index)];
            if (t.visible && o.kind != Kind::Card)
                boxes.push_back({t.x, t.y, t.thetaDeg, o.lenX, o.lenY, o.height});
        }
        w_.depth->Render(boxes, opt_.depthSigmaMm, opt_.depthDropout, seed, &f->depthMm);
    }
    if (ir) {
        std::vector<IrCard> cards;
        std::vector<IrBox> boxes;
        for (const TruthObject& t : truth) {
            const SceneObject& o = objs_[static_cast<size_t>(t.index)];
            if (!t.visible)
                continue;
            if (o.kind == Kind::Card) {
                IrCard c;
                c.glyphId = o.glyphId;
                c.cx = t.x;
                c.cy = t.y;
                c.baseZ = t.z;
                c.thetaDeg = t.thetaDeg;
                cards.push_back(c);
            } else {
                IrBox b;
                b.cx = t.x;
                b.cy = t.y;
                b.thetaDeg = t.thetaDeg;
                b.lenX = o.lenX;
                b.lenY = o.lenY;
                b.height = o.height;
                if (o.kind == Kind::Arm)
                    b.topLevel = 125, b.sideLevel = 100;
                boxes.push_back(b);
            }
        }
        IrOptions io = opt_.ir;
        io.seed = seed;
        io.contentTimeS = idx / opt_.fps;
        w_.ir->Render(cards, boxes, io, &f->ir);
    }
}

void Scenario::WriteSession(const std::string& dir, int frames, int depthEvery) const {
    pmt::SessionStream depth, mono;
    depth.name = "depth";
    depth.socket = "CAM_B";
    depth.width = mono.width = w_.depth->width();
    depth.height = mono.height = w_.depth->height();
    depth.format = pmt::PixelFormat::DepthU16Mm;
    mono.name = "mono";
    mono.socket = "CAM_B";
    mono.format = pmt::PixelFormat::Gray8;
    pmt::SessionWriter wr;
    ASSERT_TRUE(wr.Open(dir, {depth, mono}, "", 1));
    pmt::Frame f;
    for (int i = 0; i < frames; ++i) {
        const bool withDepth = i % std::max(1, depthEvery) == 0;
        RenderFrame(i, &f, withDepth, true);
        if (withDepth)
            ASSERT_TRUE(wr.WriteFrame(0, i, TimestampUs(i), 0, 0, reinterpret_cast<const uint8_t*>(f.depthMm.data()),
                                      f.depthMm.size() * 2));
        ASSERT_TRUE(wr.WriteFrame(1, i, TimestampUs(i), 0, 0, f.ir.data(), f.ir.size()));
    }
    ASSERT_TRUE(wr.Close());
}

} // namespace pmt_test
