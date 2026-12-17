// Synthetic scenario builder (M2-14): a list of objects (cards, books, arms) with poses over time ->
// matching depth and IR frames of the sim rig, plus the ground truth. Used by the card channel
// (M2-07), tracker (M2-09) and end-to-end tests.
//
//   Scenario s(World::Get(), opt);
//   int card = s.AddCard(30, -300, 100, 20);        // glyph id 30, pose x, y, theta (deg)
//   int book = s.AddBook(200, -150, 25);            // 210 x 150 x 30 mm book
//   s.MoveTo(card, 1.0, 1.5, -100, 100, 20);        // slide between t = 1.0 s and 1.5 s
//   s.Visible(card, 0.5, 4.0);                      // exists on the table in [0.5, 4.0) s
//   s.RenderFrame(i, &frame);                       // frame i at fps (depth + IR)
//
// A card lying inside a visible book's footprint rests on the book (IR plane = book top + 0.5 mm),
// otherwise on the table. Cards are invisible in depth (0.5 mm thick). Arms are boxes that occlude in
// both depth and IR.
#pragma once

#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "IrRenderer.h"
#include "SyntheticDepth.h"
#include "PMTrack/Catalog/Catalog.h"
#include "PMTrack/Pipeline/Frame.h"
#include "PMTrack/Pipeline/TrackerCore.h"

namespace pmt_test {

/** @brief Rig + catalogue + both renderers (expensive: ray tables for 1280x800; built once). */
struct World {
    std::shared_ptr<const pmt::RigContext> rig;
    pmt::Catalog catalog;
    std::unique_ptr<DepthRenderer> depth;
    std::unique_ptr<IrRenderer> ir;
    static World& Get();
    std::string rigPath() const;
    std::string catalogPath() const;
};

enum class Kind { Card, Book, Arm };

struct Keyframe {
    double t = 0, x = 0, y = 0, thetaDeg = 0;
};

struct SceneObject {
    Kind kind = Kind::Card;
    std::string typeId;
    int glyphId = -1, instance = -1, team = -1; ///< Cards (from the catalogue).
    double lenX = 0, lenY = 0, height = 0;      ///< Books and arms.
    std::vector<Keyframe> path;                 ///< Sorted by t; linear in between, clamped outside.
    double visibleFrom = 0.0, visibleTo = std::numeric_limits<double>::infinity();
};

struct TruthObject {
    int index = -1;
    Kind kind = Kind::Card;
    std::string typeId;
    int glyphId = -1, instance = -1, team = -1;
    double x = 0, y = 0, thetaDeg = 0, z = 0;
    bool visible = false;
};

struct ScenarioOptions {
    double fps = 30.0;
    double depthSigmaMm = 1.0, depthDropout = 0.003;
    IrOptions ir;
    uint32_t seed = 1;
};

class Scenario {
public:
    explicit Scenario(World& w, ScenarioOptions opt = {}) : w_(w), opt_(opt) {}

    /** @brief Card with the given glyph id (type, instance, team come from the catalogue). */
    int AddCard(int glyphId, double x, double y, double thetaDeg);
    /** @brief Book (default 210 x 150 x 30 mm), generic type. */
    int AddBook(double x, double y, double thetaDeg, double lenX = 210, double lenY = 150, double h = 30);
    /** @brief Arm / hand stand-in: a box (default 600 x 90 x 120 mm). */
    int AddArm(double x, double y, double thetaDeg, double lenX = 600, double lenY = 90, double h = 120);

    SceneObject& obj(int i) { return objs_[static_cast<size_t>(i)]; }
    const SceneObject& obj(int i) const { return objs_[static_cast<size_t>(i)]; }
    int count() const { return static_cast<int>(objs_.size()); }

    /** @brief Add a keyframe (the object holds its pose until t0 and is at the target at t1). */
    Scenario& MoveTo(int i, double t0, double t1, double x, double y, double thetaDeg);
    /** @brief Visible in [from, to) seconds. */
    Scenario& Visible(int i, double from, double to = std::numeric_limits<double>::infinity());

    double fps() const { return opt_.fps; }
    int64_t TimestampUs(int idx) const { return static_cast<int64_t>(idx * 1e6 / opt_.fps); }
    const ScenarioOptions& options() const { return opt_; }
    ScenarioOptions& options() { return opt_; }

    /** @brief Ground truth of frame @p idx (all objects, with a visible flag). */
    std::vector<TruthObject> Truth(int idx) const;
    /** @brief Render frame @p idx; sets hasDepth/hasIr as requested. */
    void RenderFrame(int idx, pmt::Frame* f, bool depth = true, bool ir = true) const;
    /** @brief Write @p frames frames as a session folder (streams "depth" and "mono") for replay; depth only every @p depthEvery-th frame. */
    void WriteSession(const std::string& dir, int frames, int depthEvery = 1) const;

private:
    World& w_;
    ScenarioOptions opt_;
    std::vector<SceneObject> objs_;
};

} // namespace pmt_test
